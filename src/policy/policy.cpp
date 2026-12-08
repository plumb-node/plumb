// Copyright (c) 2009-2010 Satoshi Nakamoto
// Copyright (c) 2009-2022 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// NOTE: This file is intended to be customised by the end user, and includes only local node policy logic

#include <policy/policy.h>

#include <coins.h>
#include <consensus/amount.h>
#include <consensus/consensus.h>
#include <consensus/validation.h>
#include <crypto/common.h>
#include <crypto/hex_base.h>
#include <kernel/mempool_options.h>
#include <policy/feerate.h>
#include <policy/settings.h>
#include <primitives/transaction.h>
#include <pubkey.h>
#include <script/interpreter.h>
#include <script/script.h>
#include <script/solver.h>
#include <serialize.h>
#include <span.h>
#include <uint256.h>
#include <util/transaction_identifier.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <limits>
#include <map>
#include <numeric>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

unsigned int g_script_size_policy_limit{DEFAULT_SCRIPT_SIZE_POLICY_LIMIT};
bool g_reject_dead_branches{DEFAULT_REJECT_DEAD_BRANCHES};
bool g_reject_bare_envelopes{DEFAULT_REJECT_BARE_ENVELOPES};
bool g_reject_fake_multisig{DEFAULT_REJECT_FAKE_MULTISIG};
bool g_reject_unverified_witness{DEFAULT_REJECT_UNVERIFIED_WITNESS};
bool g_reject_unproven_keys{DEFAULT_REJECT_UNPROVEN_KEYS};
bool g_permit_ln_revoke_leaf{DEFAULT_PERMIT_LN_REVOKE_LEAF};

CAmount GetDustThreshold(const CTxOut& txout, const CFeeRate& dustRelayFeeIn)
{
    // "Dust" is defined in terms of dustRelayFee,
    // which has units satoshis-per-kilobyte.
    // If you'd pay more in fees than the value of the output
    // to spend something, then we consider it dust.
    // A typical spendable non-segwit txout is 34 bytes big, and will
    // need a CTxIn of at least 148 bytes to spend:
    // so dust is a spendable txout less than
    // 182*dustRelayFee/1000 (in satoshis).
    // 546 satoshis at the default rate of 3000 sat/kvB.
    // A typical spendable segwit P2WPKH txout is 31 bytes big, and will
    // need a CTxIn of at least 67 bytes to spend:
    // so dust is a spendable txout less than
    // 98*dustRelayFee/1000 (in satoshis).
    // 294 satoshis at the default rate of 3000 sat/kvB.
    if (txout.scriptPubKey.IsUnspendable())
        return 0;

    size_t nSize = GetSerializeSize(txout);
    int witnessversion = 0;
    std::vector<unsigned char> witnessprogram;

    // Note this computation is for spending a Segwit v0 P2WPKH output (a 33 bytes
    // public key + an ECDSA signature). For Segwit v1 Taproot outputs the minimum
    // satisfaction is lower (a single BIP340 signature) but this computation was
    // kept to not further reduce the dust level.
    // See discussion in https://github.com/bitcoin/bitcoin/pull/22779 for details.
    if (txout.scriptPubKey.IsWitnessProgram(witnessversion, witnessprogram)) {
        // sum the sizes of the parts of a transaction input
        // with 75% segwit discount applied to the script size.
        nSize += (32 + 4 + 1 + (107 / WITNESS_SCALE_FACTOR) + 4);
    } else {
        nSize += (32 + 4 + 1 + 107 + 4); // the 148 mentioned above
    }

    return dustRelayFeeIn.GetFee(nSize);
}

bool IsDust(const CTxOut& txout, const CFeeRate& dustRelayFeeIn)
{
    return (txout.nValue < GetDustThreshold(txout, dustRelayFeeIn));
}

std::vector<uint32_t> GetDust(const CTransaction& tx, CFeeRate dust_relay_rate)
{
    std::vector<uint32_t> dust_outputs;
    for (uint32_t i{0}; i < tx.vout.size(); ++i) {
        if (IsDust(tx.vout[i], dust_relay_rate)) dust_outputs.push_back(i);
    }
    return dust_outputs;
}

/**
 * Note this must assign whichType even if returning false, in case
 * IsStandardTx ignores the "scriptpubkey" rejection.
 */
bool IsStandard(const CScript& scriptPubKey, const std::optional<unsigned>& max_datacarrier_bytes, TxoutType& whichType)
{
    std::vector<std::vector<unsigned char> > vSolutions;
    whichType = Solver(scriptPubKey, vSolutions);

    if (whichType == TxoutType::NONSTANDARD) {
        return false;
    } else if (whichType == TxoutType::MULTISIG) {
        unsigned char m = vSolutions.front()[0];
        unsigned char n = vSolutions.back()[0];
        // Support up to x-of-3 multisig txns as standard
        if (n < 1 || n > 3)
            return false;
        if (m < 1 || m > n)
            return false;
    } else if (whichType == TxoutType::NULL_DATA) {
        if (!max_datacarrier_bytes || scriptPubKey.size() > *max_datacarrier_bytes) {
            return false;
        }
    }

    return true;
}

/** The magic every Counterparty message begins with. */
static constexpr std::string_view CNTRPRTY{"CNTRPRTY"};

/**
 * The obfuscation keystream is keyed only by the txid, so it is the same for every output of a
 * transaction. Computing it once keeps the cost of the check per transaction rather than per
 * output, which matters because a transaction may carry thousands of OP_RETURN outputs.
 */
static std::array<unsigned char, CNTRPRTY.size()> CounterpartyKeystream(const Txid& txid)
{
    const uint256& id{txid.ToUint256()};
    unsigned char key[uint256::size()];
    std::reverse_copy(id.begin(), id.end(), key);

    unsigned char S[256];
    for (unsigned int i{0}; i < 256; ++i) S[i] = i;
    for (unsigned int i{0}, j{0}; i < 256; ++i) {
        j = (j + S[i] + key[i % sizeof(key)]) & 0xff;
        std::swap(S[i], S[j]);
    }

    std::array<unsigned char, CNTRPRTY.size()> keystream;
    for (unsigned int n{0}, i{0}, j{0}; n < keystream.size(); ++n) {
        i = (i + 1) & 0xff;
        j = (j + S[i]) & 0xff;
        std::swap(S[i], S[j]);
        keystream[n] = S[(S[i] + S[j]) & 0xff];
    }
    return keystream;
}

/**
 * Counterparty stores its message in an OP_RETURN payload obfuscated with RC4, keyed by the first
 * input's txid in RPC (reversed) byte order. It is an asset protocol, and its issuance is what
 * anchors the Stamps overlay protocols to the chain whenever they encode the file into
 * OP_RETURN-carrying outputs; the older bare multisig encoding carries no OP_RETURN and is
 * already non-standard by default.
 *
 * Counterparty only parses an output shaped as OP_RETURN followed by exactly one push, so taking
 * the payload positionally matches its own grammar. Prepending an opcode to dodge this check also
 * stops Counterparty from reading the message, so it buys nothing.
 */
static bool IsCounterpartyMessage(const CScript& scriptPubKey, const std::array<unsigned char, CNTRPRTY.size()>& keystream)
{
    opcodetype opcode;
    std::vector<unsigned char> data;
    CScript::const_iterator pc{scriptPubKey.begin()};
    // Skip the OP_RETURN, then take the payload push.
    if (!scriptPubKey.GetOp(pc, opcode, data)) return false;
    if (!scriptPubKey.GetOp(pc, opcode, data)) return false;
    if (data.size() < CNTRPRTY.size()) return false;

    for (size_t n{0}; n < CNTRPRTY.size(); ++n) {
        if ((data[n] ^ keystream[n]) != CNTRPRTY[n]) return false;
    }
    return true;
}

/** The data pushes after an OP_RETURN, joined, and the length of the first one. */
struct NullDataPushes {
    std::string joined;
    size_t first_len{0};
};

/**
 * Pushnums carry no bytes and are skipped, as Omni Core's own reader skips them, so an OP_1 in
 * front of a payload does not hide it. Solver only calls a script NULL_DATA when everything
 * after the OP_RETURN is a push. One pass over the script; the payload is copied once.
 */
static std::optional<NullDataPushes> GetNullDataPushes(const CScript& scriptPubKey)
{
    opcodetype opcode;
    std::vector<unsigned char> data;
    NullDataPushes pushes;
    bool seen{false};
    CScript::const_iterator pc{scriptPubKey.begin()};
    if (!scriptPubKey.GetOp(pc, opcode) || opcode != OP_RETURN) return std::nullopt;
    while (pc < scriptPubKey.end()) {
        if (!scriptPubKey.GetOp(pc, opcode, data)) return std::nullopt;
        if (opcode > OP_PUSHDATA4) continue;
        if (!seen) pushes.first_len = data.size();
        seen = true;
        pushes.joined.append(data.begin(), data.end());
    }
    return pushes;
}

static bool IsJsonSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

/**
 * Read the JSON string that starts at s[i], a '"', and leave i after its closing quote. Escapes
 * below U+0080 are decoded, so "p" reads as "p"; anything above becomes '\x80', which no key
 * we look for contains. Other bytes are taken as they are, whether or not they are valid UTF-8.
 */
static std::optional<std::string> ReadJsonString(std::string_view s, size_t& i)
{
    std::string out;
    for (++i; i < s.size();) {
        const char c{s[i++]};
        if (c == '"') return out;
        if (c != '\\') {
            out += c;
            continue;
        }
        if (i >= s.size()) return std::nullopt;
        const char e{s[i++]};
        switch (e) {
        case '"': case '\\': case '/': out += e; break;
        case 'b': out += '\b'; break;
        case 'f': out += '\f'; break;
        case 'n': out += '\n'; break;
        case 'r': out += '\r'; break;
        case 't': out += '\t'; break;
        case 'u': {
            if (s.size() - i < 4) return std::nullopt;
            unsigned int cp{0};
            for (int k{0}; k < 4; ++k) {
                const int d{HexDigit(s[i++])};
                if (d < 0) return std::nullopt;
                cp = cp * 16 + d;
            }
            out += cp < 0x80 ? char(cp) : '\x80';
            break;
        }
        default: return std::nullopt;
        }
    }
    return std::nullopt;
}

/** Skip the JSON value that starts at s[i]; false if it is cut off or empty. */
static bool SkipJsonValue(std::string_view s, size_t& i)
{
    if (s[i] == '"') return ReadJsonString(s, i).has_value();
    if (s[i] == '{' || s[i] == '[') {
        int depth{0};
        while (i < s.size()) {
            const char c{s[i]};
            if (c == '"') {
                if (!ReadJsonString(s, i)) return false;
                continue;
            }
            ++i;
            if (c == '{' || c == '[') ++depth;
            if ((c == '}' || c == ']') && --depth == 0) return true;
        }
        return false;
    }
    const size_t start{i};
    while (i < s.size() && s[i] != ',' && s[i] != '}' && !IsJsonSpace(s[i])) ++i;
    return i > start;
}

/**
 * BRC-20 and the protocols copied from it, ico-20 and crc-20 among them, write each operation as
 * a JSON object whose "p" member names the protocol: {"p":"ico-20","op":"mint","tick":"LEAF"}.
 * This matches an object with a top-level "p" member whose value is a string. It also matches
 * with a UTF-8 byte order mark in front, duplicate keys (any "p" with a string value counts),
 * escaped key characters, bytes that are not valid UTF-8, or anything after the "p" member,
 * some of which a strict parser rejects. Data that only begins with '{' does not match. Linear
 * in the payload, which IsStandard has already capped at -datacarriersize.
 */
static bool IsJsonTokenMessage(std::string_view s)
{
    size_t i{s.starts_with("\xEF\xBB\xBF") ? 3u : 0u};
    const auto skip_space = [&] { while (i < s.size() && IsJsonSpace(s[i])) ++i; };
    skip_space();
    if (i >= s.size() || s[i] != '{') return false;
    ++i;
    while (true) {
        skip_space();
        if (i >= s.size() || s[i] != '"') return false;
        const auto key{ReadJsonString(s, i)};
        if (!key) return false;
        skip_space();
        if (i >= s.size() || s[i] != ':') return false;
        ++i;
        skip_space();
        if (i >= s.size()) return false;
        if (*key == "p" && s[i] == '"') return ReadJsonString(s, i).has_value();
        if (!SkipJsonValue(s, i)) return false;
        skip_space();
        if (i >= s.size() || s[i] != ',') return false;
        ++i;
    }
}

/**
 * Omni Layer messages in an OP_RETURN (its class C encoding). Omni Core takes the output when the
 * first data push begins with "omni", then joins the pushes and reads a big-endian 16-bit version
 * (0 or 1 so far) and a 16-bit type after the marker. Requiring the version's zero high byte
 * keeps text that starts with "omni" out.
 */
static bool IsOmniMessage(const NullDataPushes& pushes)
{
    // The marker is in the first push when that push holds at least its four bytes
    return pushes.first_len >= 4 && pushes.joined.starts_with("omni") && pushes.joined.size() >= 8 && pushes.joined[4] == '\0';
}

static inline bool MaybeReject_(std::string& out_reason, const std::string& reason, const std::string& reason_prefix, const ignore_rejects_type& ignore_rejects) {
    if (ignore_rejects.count(reason_prefix + reason)) {
        return false;
    }

    out_reason = reason_prefix + reason;
    return true;
}

#define MaybeReject(reason)  do {  \
    if (MaybeReject_(out_reason, reason, reason_prefix, ignore_rejects)) {  \
        return false;  \
    }  \
} while(0)

bool IsStandardTx(const CTransaction& tx, const kernel::MemPoolOptions& opts, std::string& out_reason, const ignore_rejects_type& ignore_rejects)
{
    const std::string reason_prefix;

    if (tx.version > TX_MAX_STANDARD_VERSION || tx.version < 1) {
        MaybeReject("version");
    }

    // Extremely large transactions with lots of inputs can cost the network
    // almost as much to process as they cost the sender in fees, because
    // computing signature hashes is O(ninputs*txsize). Limiting transactions
    // to MAX_STANDARD_TX_WEIGHT mitigates CPU exhaustion attacks.
    unsigned int sz = GetTransactionWeight(tx);
    if (sz > MAX_STANDARD_TX_WEIGHT) {
        MaybeReject("tx-size");
    }

    if (tx.nLockTime == 21 && opts.reject_parasites) {
        MaybeReject("parasite-cat21");
    }

    for (const CTxIn& txin : tx.vin)
    {
        // Biggest 'standard' txin involving only keys is a 15-of-15 P2SH
        // multisig with compressed keys (remember the MAX_SCRIPT_ELEMENT_SIZE byte limit on
        // redeemScript size). That works out to a (15*(33+1))+3=513 byte
        // redeemScript, 513+1+15*(73+1)+3=1627 bytes of scriptSig, which
        // we round off to 1650(MAX_STANDARD_SCRIPTSIG_SIZE) bytes for
        // some minor future-proofing. That's also enough to spend a
        // 20-of-20 CHECKMULTISIG scriptPubKey, though such a scriptPubKey
        // is not considered standard.
        if (txin.scriptSig.size() > std::min(MAX_STANDARD_SCRIPTSIG_SIZE, g_script_size_policy_limit)) {
            MaybeReject("scriptsig-size");
        }
        if (!txin.scriptSig.IsPushOnly()) {
            MaybeReject("scriptsig-not-pushonly");
        }
    }

    unsigned int nDataOut = 0;
    unsigned int n_dust{0};
    unsigned int n_monetary{0};
    TxoutType whichType;
    std::optional<std::array<unsigned char, CNTRPRTY.size()>> cntrprty_keystream;
    std::vector<size_t> null_data_outs;
    for (size_t i{tx.vout.size()}; i; ) {
        const CTxOut& txout = tx.vout[--i];

        if (txout.scriptPubKey.size() > g_script_size_policy_limit) {
            MaybeReject("scriptpubkey-size");
        }

        if (!::IsStandard(txout.scriptPubKey, opts.max_datacarrier_bytes, whichType)) {
            MaybeReject("scriptpubkey");
        }

        if (whichType == TxoutType::WITNESS_UNKNOWN && !opts.acceptunknownwitness) {
            MaybeReject("scriptpubkey-unknown-witnessversion");
        }

        if (whichType == TxoutType::ANCHOR && !opts.permitephemeral_anchor) {
            MaybeReject("anchor");
        }

        if (IsDust(txout, opts.dust_relay_feerate)) {
            if (whichType != TxoutType::ANCHOR && !opts.permitephemeral_send) {
                MaybeReject("dust-nonanchor");
            }
            if (txout.nValue && !opts.permitephemeral_dust) {
                MaybeReject("dust-nonzero");
            }
            ++n_dust;
        } else if (whichType != TxoutType::NULL_DATA) {
            ++n_monetary;
        }

        if (whichType == TxoutType::NULL_DATA) {
            if (opts.reject_tokens) {
                if (txout.scriptPubKey.size() > 2 && txout.scriptPubKey[1] == OP_13) {
                    MaybeReject("tokens-runes");
                }
                if (!tx.vin.empty()) {
                    if (!cntrprty_keystream) cntrprty_keystream = CounterpartyKeystream(tx.vin[0].prevout.hash);
                    if (IsCounterpartyMessage(txout.scriptPubKey, *cntrprty_keystream)) {
                        MaybeReject("tokens-counterparty");
                    }
                }
                null_data_outs.push_back(i);
            }
            nDataOut++;
            continue;
        }
        else if ((whichType == TxoutType::PUBKEY) && (!opts.permit_bare_pubkey)) {
            MaybeReject("bare-pubkey");
        }
        else if ((whichType == TxoutType::MULTISIG) && (!opts.permit_bare_multisig)) {
            MaybeReject("bare-multisig");
        }
        else if (whichType == TxoutType::WITNESS_V0_SCRIPTHASH && opts.reject_tokens && txout.scriptPubKey.IsOLGA(tx.vout.size() - i))  {
            MaybeReject("tokens-olga");
        }
    }

    // Only MAX_DUST_OUTPUTS_PER_TX dust is permitted(on otherwise valid ephemeral dust)
    if (n_dust > MAX_DUST_OUTPUTS_PER_TX) {
        MaybeReject("dust");
    }

    // only one OP_RETURN txout is permitted
    if (nDataOut > 1) {
        MaybeReject("multi-op-return");
    }

    // Token messages are looked for only after the check above, so a peer can make this read one
    // OP_RETURN script per transaction, not every output of a transaction refused anyway; only an
    // RPC caller can ignore multi-op-return, and then every OP_RETURN output is read. The bound per
    // script: IsStandard above has refused any OP_RETURN script over -datacarriersize (at most
    // MAX_OUTPUT_DATA_SIZE bytes), GetNullDataPushes walks it once and copies its pushes once, and
    // each reader walks that copy left to right once, decoding keys into strings no longer than
    // the copy. Nothing recurses, and beyond the index list (one entry per OP_RETURN output, filled
    // only with -rejecttokens on) nothing is allocated that does not come from the script. The JSON
    // scanner reads the pushes joined only: the first push is a prefix of them and the scanner
    // returns true before it needs a byte past the "p" value, so a match on the first push alone
    // is a match on the joined pushes. -rejecttokenmessages=0 turns off this part of -rejecttokens
    // only.
    if (opts.reject_tokens && opts.reject_token_messages) {
        for (const size_t i : null_data_outs) {
            if (const auto pushes{GetNullDataPushes(tx.vout[i].scriptPubKey)}) {
                if (IsJsonTokenMessage(pushes->joined)) {
                    MaybeReject("tokens-json");
                }
                if (IsOmniMessage(*pushes)) {
                    MaybeReject("tokens-omni");
                }
            }
        }
    }

    if (!n_monetary) {
        if (nDataOut && !opts.permitbaredatacarrier) {
            MaybeReject("bare-datacarrier");
        }
        if ((!nDataOut) && !opts.permitbareanchor) {
            MaybeReject("bare-anchor");
        }
    }

    return true;
}

/**
 * Check the total number of non-witness sigops across the whole transaction, as per BIP54.
 */
static bool CheckSigopsBIP54(const CTransaction& tx, const CCoinsViewCache& inputs, const kernel::MemPoolOptions& opts)
{
    Assert(!tx.IsCoinBase());

    unsigned int sigops{0};
    for (const auto& txin: tx.vin) {
        const auto& prev_txo{inputs.AccessCoin(txin.prevout).out};

        // Unlike the existing block wide sigop limit which counts sigops present in the block
        // itself (including the scriptPubKey which is not executed until spending later), BIP54
        // counts sigops in the block where they are potentially executed (only).
        // This means sigops in the spent scriptPubKey count toward the limit.
        // `fAccurate` means correctly accounting sigops for CHECKMULTISIGs(VERIFY) with 16 pubkeys
        // or fewer. This method of accounting was introduced by BIP16, and BIP54 reuses it.
        // The GetSigOpCount call on the previous scriptPubKey counts both bare and P2SH sigops.
        sigops += txin.scriptSig.GetSigOpCount(/*fAccurate=*/true);
        sigops += prev_txo.scriptPubKey.GetSigOpCount(txin.scriptSig);

        if (sigops > opts.maxtxlegacysigops) {
            return false;
        }
    }

    return true;
}

/**
 * Check transaction inputs to mitigate two
 * potential denial-of-service attacks:
 *
 * 1. scriptSigs with extra data stuffed into them,
 *    not consumed by scriptPubKey (or P2SH script)
 * 2. P2SH scripts with a crazy number of expensive
 *    CHECKSIG/CHECKMULTISIG operations
 *
 * Why bother? To avoid denial-of-service attacks; an attacker
 * can submit a standard HASH... OP_EQUAL transaction,
 * which will get accepted into blocks. The redemption
 * script can be anything; an attacker could use a very
 * expensive-to-check-upon-redemption script like:
 *   DUP CHECKSIG DROP ... repeated 100 times... OP_1
 *
 * Note that only the non-witness portion of the transaction is checked here.
 *
 * We also check the total number of non-witness sigops across the whole transaction, as per BIP54.
 */
bool AreInputsStandard(const CTransaction& tx, const CCoinsViewCache& mapInputs, const kernel::MemPoolOptions& opts, const std::string& reason_prefix, std::string& out_reason, const ignore_rejects_type& ignore_rejects)
{
    if (tx.IsCoinBase()) {
        return true; // Coinbases don't use vin normally
    }

    if (!CheckSigopsBIP54(tx, mapInputs, opts)) {
        MaybeReject("sigops-toomany-overall");
    }

    for (unsigned int i = 0; i < tx.vin.size(); i++) {
        const CTxOut& prev = mapInputs.AccessCoin(tx.vin[i].prevout).out;

        if (prev.scriptPubKey.size() > g_script_size_policy_limit) {
            MaybeReject("script-size");
        }

        std::vector<std::vector<unsigned char> > vSolutions;
        TxoutType whichType = Solver(prev.scriptPubKey, vSolutions);
        if (whichType == TxoutType::NONSTANDARD) {
            MaybeReject("script-unknown");
        } else if (whichType == TxoutType::WITNESS_UNKNOWN) {
            // WITNESS_UNKNOWN failures are typically also caught with a policy
            // flag in the script interpreter, but it can be helpful to catch
            // this type of NONSTANDARD transaction earlier in transaction
            // validation.
            MaybeReject("witness-unknown");
        } else if (whichType == TxoutType::SCRIPTHASH) {
            if (!tx.vin[i].scriptSig.IsPushOnly()) {
                // The only way we got this far, is if the user ignored scriptsig-not-pushonly.
                // However, this case is invalid, and will be caught later on.
                // But for now, we don't want to run the [possibly expensive] script here.
                continue;
            }
            std::vector<std::vector<unsigned char> > stack;
            // convert the scriptSig into a stack, so we can inspect the redeemScript
            if (!EvalScript(stack, tx.vin[i].scriptSig, SCRIPT_VERIFY_NONE, BaseSignatureChecker(), SigVersion::BASE))
            {
                // This case is also invalid or a bug
                out_reason = reason_prefix + "scriptsig-failure";
                return false;
            }
            if (stack.empty())
            {
                // Also invalid
                out_reason = reason_prefix + "scriptcheck-missing";
                return false;
            }
            CScript subscript(stack.back().begin(), stack.back().end());
            if (subscript.size() > g_script_size_policy_limit) {
                MaybeReject("scriptcheck-size");
            }
            if (subscript.GetSigOpCount(true) > MAX_P2SH_SIGOPS) {
                MaybeReject("scriptcheck-sigops");
            }
        }
    }

    return true;
}

bool IsWitnessStandard(const CTransaction& tx, const CCoinsViewCache& mapInputs, const std::string& reason_prefix, std::string& out_reason, const ignore_rejects_type& ignore_rejects)
{
    if (tx.IsCoinBase())
        return true; // Coinbases are skipped

    for (unsigned int i = 0; i < tx.vin.size(); i++)
    {
        // We don't care if witness for this input is empty, since it must not be bloated.
        // If the script is invalid without witness, it would be caught sooner or later during validation.
        if (tx.vin[i].scriptWitness.IsNull())
            continue;

        const CTxOut &prev = mapInputs.AccessCoin(tx.vin[i].prevout).out;

        // get the scriptPubKey corresponding to this input:
        CScript prevScript = prev.scriptPubKey;

        // witness stuffing detected
        if (prevScript.IsPayToAnchor()) {
            MaybeReject("anchor-not-empty");
        }

        bool p2sh = false;
        if (prevScript.IsPayToScriptHash()) {
            std::vector <std::vector<unsigned char> > stack;
            // If the scriptPubKey is P2SH, we try to extract the redeemScript casually by converting the scriptSig
            // into a stack. We do not check IsPushOnly nor compare the hash as these will be done later anyway.
            // If the check fails at this stage, we know that this txid must be a bad one.
            if (!EvalScript(stack, tx.vin[i].scriptSig, SCRIPT_VERIFY_NONE, BaseSignatureChecker(), SigVersion::BASE))
            {
                out_reason = reason_prefix + "scriptsig-failure";
                return false;
            }
            if (stack.empty())
            {
                out_reason = reason_prefix + "scriptcheck-missing";
                return false;
            }
            prevScript = CScript(stack.back().begin(), stack.back().end());
            p2sh = true;
        }

        int witnessversion = 0;
        std::vector<unsigned char> witnessprogram;

        // Non-witness program must not be associated with any witness
        if (!prevScript.IsWitnessProgram(witnessversion, witnessprogram))
        {
            out_reason = reason_prefix + "nonwitness-input";
            return false;
        }

        if (GetSerializeSize(tx.vin[i].scriptWitness.stack) > g_script_size_policy_limit) {
            MaybeReject("witness-size");
        }

        // Check P2WSH standard limits
        if (witnessversion == 0 && witnessprogram.size() == WITNESS_V0_SCRIPTHASH_SIZE) {
            if (tx.vin[i].scriptWitness.stack.back().size() > MAX_STANDARD_P2WSH_SCRIPT_SIZE)
                MaybeReject("script-size");
            size_t sizeWitnessStack = tx.vin[i].scriptWitness.stack.size() - 1;
            if (sizeWitnessStack > MAX_STANDARD_P2WSH_STACK_ITEMS)
                MaybeReject("stackitem-count");
            for (unsigned int j = 0; j < sizeWitnessStack; j++) {
                if (tx.vin[i].scriptWitness.stack[j].size() > MAX_STANDARD_P2WSH_STACK_ITEM_SIZE)
                    MaybeReject("stackitem-size");
            }
        }

        // Check policy limits for Taproot spends:
        // - MAX_STANDARD_TAPSCRIPT_STACK_ITEM_SIZE limit for stack item size
        // - No annexes
        if (witnessversion == 1 && witnessprogram.size() == WITNESS_V1_TAPROOT_SIZE && !p2sh) {
            // Taproot spend (non-P2SH-wrapped, version 1, witness program size 32; see BIP 341)
            Span stack{tx.vin[i].scriptWitness.stack};
            if (stack.size() >= 2 && !stack.back().empty() && stack.back()[0] == ANNEX_TAG) {
                // Annexes are nonstandard as long as no semantics are defined for them.
                MaybeReject("taproot-annex");
                // If reject reason is ignored, continue as if the annex wasn't there.
                SpanPopBack(stack);
            }
            if (stack.size() >= 2) {
                // Script path spend (2 or more stack elements after removing optional annex)
                const auto& control_block = SpanPopBack(stack);
                SpanPopBack(stack); // Ignore script
                if (control_block.empty()) {
                    // Empty control block is invalid
                    out_reason = reason_prefix + "taproot-control-missing";
                    return false;
                }
                if ((control_block[0] & TAPROOT_LEAF_MASK) == TAPROOT_LEAF_TAPSCRIPT) {
                    // Leaf version 0xc0 (aka Tapscript, see BIP 342)
                    if (!ignore_rejects.count(reason_prefix + "taproot-stackitem-size")) {
                    for (const auto& item : stack) {
                            if (item.size() > MAX_STANDARD_TAPSCRIPT_STACK_ITEM_SIZE) {
                                out_reason = reason_prefix + "taproot-stackitem-size";
                                return false;
                            }
                        }
                    }
                }
            } else if (stack.size() == 1) {
                // Key path spend (1 stack element after removing optional annex)
                // (no policy rules apply)
            } else {
                // 0 stack elements; this is already invalid by consensus rules
                out_reason = reason_prefix + "taproot-witness-missing";
                return false;
            }
        }
    }
    return true;
}

bool SpendsNonAnchorWitnessProg(const CTransaction& tx, const CCoinsViewCache& prevouts)
{
    if (tx.IsCoinBase()) {
        return false;
    }

    int version;
    std::vector<uint8_t> program;
    for (const auto& txin: tx.vin) {
        const auto& prev_spk{prevouts.AccessCoin(txin.prevout).out.scriptPubKey};

        // Note this includes not-yet-defined witness programs.
        if (prev_spk.IsWitnessProgram(version, program) && !prev_spk.IsPayToAnchor(version, program)) {
            return true;
        }

        // For P2SH extract the redeem script and check if it spends a non-Taproot witness program. Note
        // this is fine to call EvalScript (as done in AreInputsStandard/IsWitnessStandard) because this
        // function is only ever called after IsStandardTx, which checks the scriptsig is pushonly.
        if (prev_spk.IsPayToScriptHash()) {
            // If EvalScript fails or results in an empty stack, the transaction is invalid by consensus.
            std::vector <std::vector<uint8_t>> stack;
            if (!EvalScript(stack, txin.scriptSig, SCRIPT_VERIFY_NONE, BaseSignatureChecker{}, SigVersion::BASE)
                || stack.empty()) {
                continue;
            }
            const CScript redeem_script{stack.back().begin(), stack.back().end()};
            if (redeem_script.IsWitnessProgram(version, program)) {
                return true;
            }
        }
    }

    return false;
}

int64_t GetVirtualTransactionSize(int64_t nWeight, int64_t nSigOpCost, unsigned int bytes_per_sigop)
{
    return (std::max(nWeight, nSigOpCost * bytes_per_sigop) + WITNESS_SCALE_FACTOR - 1) / WITNESS_SCALE_FACTOR;
}

int64_t GetVirtualTransactionSize(const CTransaction& tx, int64_t nSigOpCost, unsigned int bytes_per_sigop)
{
    return GetVirtualTransactionSize(GetTransactionWeight(tx), nSigOpCost, bytes_per_sigop);
}

int64_t GetVirtualTransactionInputSize(const CTxIn& txin, int64_t nSigOpCost, unsigned int bytes_per_sigop)
{
    return GetVirtualTransactionSize(GetTransactionInputWeight(txin), nSigOpCost, bytes_per_sigop);
}

std::pair<CScript, unsigned int> GetScriptForTransactionInput(CScript prevScript, const CTxIn& txin)
{
    bool p2sh = false;
    if (prevScript.IsPayToScriptHash()) {
        std::vector <std::vector<unsigned char> > stack;
        if (!EvalScript(stack, txin.scriptSig, SCRIPT_VERIFY_NONE, BaseSignatureChecker(), SigVersion::BASE)) {
            return std::make_pair(CScript(), 0);
        }
        if (stack.empty()) {
            return std::make_pair(CScript(), 0);
        }
        prevScript = CScript(stack.back().begin(), stack.back().end());
        p2sh = true;
    }

    int witnessversion = 0;
    std::vector<unsigned char> witnessprogram;

    if (!prevScript.IsWitnessProgram(witnessversion, witnessprogram)) {
        // For P2SH, scriptSig is always push-only, so the actual script is only the last stack item
        // For non-P2SH, prevScript is likely the real script, but not part of this transaction, and scriptSig could very well be executable, so return the latter instead
        return std::make_pair(p2sh ? prevScript : txin.scriptSig, WITNESS_SCALE_FACTOR);
    }

    Span stack{txin.scriptWitness.stack};

    if (witnessversion == 0 && witnessprogram.size() == WITNESS_V0_SCRIPTHASH_SIZE) {
        if (stack.empty()) return std::make_pair(CScript(), 0);  // invalid
        auto& script_data = stack.back();
        prevScript = CScript(script_data.begin(), script_data.end());
        return std::make_pair(prevScript, 1);
    }

    if (witnessversion == 1 && witnessprogram.size() == WITNESS_V1_TAPROOT_SIZE && !p2sh) {
        if (stack.size() >= 2 && !stack.back().empty() && stack.back()[0] == ANNEX_TAG) {
            SpanPopBack(stack);
        }
        if (stack.size() >= 2) {
            SpanPopBack(stack);  // Ignore control block
            prevScript = CScript(stack.back().begin(), stack.back().end());
            return std::make_pair(prevScript, 1);
        }
    }

    return std::make_pair(CScript(), 0);
}

/**
 * Whether to look for dead branches in this input. A witness over the script size
 * limit fails IsWitnessStandard right after, so following its constants would be
 * work spent on a transaction that is rejected anyway.
 */
static bool FollowDeadBranches(const CTxIn& txin)
{
    return ::g_reject_dead_branches && GetSerializeSize(txin.scriptWitness.stack) <= g_script_size_policy_limit;
}

namespace {

/** The hash or x-only key of a single-hash output type; empty for any other script. */
std::vector<unsigned char> OutputProgram(const CScript& script, TxoutType& type)
{
    std::vector<std::vector<unsigned char>> solutions;
    type = Solver(script, solutions);
    switch (type) {
    case TxoutType::PUBKEYHASH:
    case TxoutType::SCRIPTHASH:
    case TxoutType::WITNESS_V0_KEYHASH:
    case TxoutType::WITNESS_V0_SCRIPTHASH:
    case TxoutType::WITNESS_V1_TAPROOT:
        return solutions[0];
    default:
        return {};
    }
}

/**
 * A hash or x-only key is uniformly random. One byte value turning up
 * DATA_OUTPUT_BYTE_MULTIPLICITY times has probability 1.3e-10 in 32 random
 * bytes and 1.7e-12 in 20; a run of DATA_OUTPUT_BYTE_RUN identical bytes
 * 2.5e-11 and 1.4e-11. Length prefixes, headers, padding and plain text all
 * trip one or the other. The all-zero hash is the conventional burn address
 * and carries no payload, so it is left alone.
 */
bool ProgramLooksLikeData(const std::vector<unsigned char>& program)
{
    if (std::all_of(program.begin(), program.end(), [](unsigned char b) { return b == 0; })) return false;
    // A vanity prefix such as 1111111 or bc1qqqqqqq is leading zero bytes, each one
    // 256 times the work to grind, so up to DATA_OUTPUT_VANITY_ZEROS are skipped (2^56
    // tries on average). A longer run is judged in full: chosen data such as a small
    // number padded with zeros starts that way too.
    auto start{std::find_if(program.begin(), program.end(), [](unsigned char b) { return b != 0; })};
    if (size_t(start - program.begin()) > DATA_OUTPUT_VANITY_ZEROS) start = program.begin();
    unsigned int counts[256]{};
    unsigned int run{0};
    unsigned char last{0};
    for (auto it{start}; it != program.end(); ++it) {
        const unsigned char b{*it};
        if (++counts[b] >= DATA_OUTPUT_BYTE_MULTIPLICITY) return true;
        run = (run && b == last) ? run + 1 : 1;
        if (run >= DATA_OUTPUT_BYTE_RUN) return true;
        last = b;
    }
    return false;
}

} // namespace

bool IsLightningCommitmentShape(const CTransaction& tx)
{
    return tx.vin.size() == 1 && (tx.nLockTime >> 24) == 0x20 && (tx.vin[0].nSequence >> 24) == 0x80;
}

std::vector<size_t> DataOutputBytes(const CTransaction& tx, const CCoinsViewCache* view)
{
    const size_t n{tx.vout.size()};
    // Outputs that pay the script of a coin this transaction spends, such as change
    // back to a vanity address; looked up by script without copying any
    std::vector<bool> spent(n, false);
    if (view && n) {
        std::vector<size_t> by_script(n);
        std::iota(by_script.begin(), by_script.end(), 0);
        const auto script_order = [&tx](size_t a, size_t b) { return tx.vout[a].scriptPubKey < tx.vout[b].scriptPubKey; };
        std::sort(by_script.begin(), by_script.end(), script_order);
        for (const CTxIn& txin : tx.vin) {
            const Coin& coin{view->AccessCoin(txin.prevout)};
            if (coin.IsSpent()) continue;
            const CScript& script{coin.out.scriptPubKey};
            auto it{std::lower_bound(by_script.begin(), by_script.end(), script, [&tx](size_t a, const CScript& s) { return tx.vout[a].scriptPubKey < s; })};
            // The outputs paying one script sit together and are marked together, so
            // a script already seen is skipped: each output is visited at most once
            if (it == by_script.end() || spent[*it]) continue;
            for (; it != by_script.end() && tx.vout[*it].scriptPubKey == script; ++it) spent[*it] = true;
        }
    }
    std::vector<size_t> program_size(n, 0);
    std::vector<TxoutType> types(n, TxoutType::NONSTANDARD);
    std::vector<bool> in_run(n, false);
    std::vector<bool> data(n, false);
    std::vector<bool> covered(n, false);
    std::map<CAmount, std::set<std::vector<unsigned char>>> run_programs;
    std::vector<bool> small(n, false);
    std::set<std::vector<unsigned char>> small_programs;
    unsigned int curve_checks{0};
    // A Lightning node must be able to broadcast its commitment whatever its
    // channel holds, so a transaction laid out as one gets only the curve check
    // and the dust run, which no commitment trips (see below). Copying that
    // layout gets a payload past the other rules, as whitening it or splitting
    // a funding into transactions of fewer outputs already does.
    //
    // The byte tells judge only outputs of DATA_OUTPUT_TELL_MAX_VALUE or less.
    // A data output is burned, so a carrier pays it as little as relay allows:
    // from block 961,640 to 985,220 every output a tell caught was paid 546 sat
    // or less, but for one 0.0275 BTC burn.
    const bool lightning_commitment{IsLightningCommitmentShape(tx)};

    for (size_t i{0}; i < n; ++i) {
        const CTxOut& txout{tx.vout[i]};
        if (covered[i]) continue;
        if (const size_t olga_bytes{txout.scriptPubKey.IsOLGA(n - i)}; olga_bytes) {
            // The OLGA detector counts this header and its chunks already
            const size_t olga_outputs{olga_bytes / (WITNESS_V0_SCRIPTHASH_SIZE + /* script length */ 1 + /* amount */ 8)};
            for (size_t j{i}; j < std::min(n, i + olga_outputs); ++j) covered[j] = true;
            continue;
        }
        const auto program{OutputProgram(txout.scriptPubKey, types[i])};
        if (program.empty()) continue;
        program_size[i] = program.size();
        if (spent[i]) {
            // A real hash or key, whatever it looks like
        } else if (!lightning_commitment && txout.nValue <= DATA_OUTPUT_TELL_MAX_VALUE && ProgramLooksLikeData(program)) {
            data[i] = true;
        } else if (types[i] == TxoutType::WITNESS_V1_TAPROOT && curve_checks < DATA_OUTPUT_CURVE_CHECKS) {
            // Not a point on the curve: nobody can ever spend this. The check
            // costs a field square root, so only the first
            // DATA_OUTPUT_CURVE_CHECKS taproot outputs get it. A whitened
            // chunk is off the curve half the time, so a payload among them
            // trips this and the sibling rule marks the rest of its chunks.
            ++curve_checks;
            if (!XOnlyPubKey{program}.IsFullyValid()) data[i] = true;
        }
        if (types[i] == TxoutType::WITNESS_V0_SCRIPTHASH && txout.nValue <= DATA_OUTPUT_RUN_MAX_VALUE) {
            in_run[i] = true;
            run_programs[txout.nValue].insert(program);
        }
        if ((types[i] == TxoutType::WITNESS_V0_SCRIPTHASH || types[i] == TxoutType::SCRIPTHASH) && txout.nValue <= DATA_OUTPUT_SMALL_MAX_VALUE) {
            small[i] = true;
            small_programs.insert(program);
        }
    }

    // A payload is spread over several outputs, and its other chunks may be
    // whitened, so anything caught marks its siblings of the same type and
    // value. Separately, DATA_OUTPUT_DUST_RUN or more distinct P2WSH outputs
    // sharing one value of at most DATA_OUTPUT_RUN_MAX_VALUE are data on their
    // own: encoders pay every chunk the same, and padding repeats one script.
    // A Lightning commitment has no P2WSH output that small but its 330-sat
    // anchors, two at most: BOLT 2 keeps the dust limit at 354 sat or more
    // and BOLT 3 trims balance and HTLC outputs below it, while HTLCs can
    // share one amount, so the run stops below 354. Taproot is left to the
    // curve check, since a run of small taproot outputs is ordinals postage,
    // not a payload. Whitened chunks at distinct values, above
    // DATA_OUTPUT_RUN_MAX_VALUE or in 20-byte outputs are not caught by it,
    // since only their layout would mark them as data.
    //
    // Whatever the values, DATA_OUTPUT_SMALL_RUN or more distinct P2WSH or
    // P2SH scripts paid at most DATA_OUTPUT_SMALL_MAX_VALUE each are data, so
    // stepping each output's value by a sat does not help. That is a BPUB
    // funding: hundreds of small outputs whose scripts the spend reveals as
    // multisig keys carrying a file, through P2WSH or P2SH-P2WSH alike.
    // A Lightning commitment can carry hundreds of HTLCs that small, so a
    // transaction laid out as one is left out. A funding split into
    // transactions of fewer outputs, or
    // paying each output more than DATA_OUTPUT_SMALL_MAX_VALUE, is not
    // caught.
    std::set<std::pair<TxoutType, CAmount>> data_groups;
    for (size_t i{0}; i < n; ++i) {
        if (data[i]) data_groups.emplace(types[i], tx.vout[i].nValue);
    }
    const bool small_run{!lightning_commitment && small_programs.size() >= DATA_OUTPUT_SMALL_RUN};
    std::vector<size_t> ret(n, 0);
    for (size_t i{0}; i < n; ++i) {
        if (!program_size[i] || spent[i]) continue;
        const bool sibling{data_groups.count({types[i], tx.vout[i].nValue}) > 0};
        const bool dust_run{in_run[i] && run_programs[tx.vout[i].nValue].size() >= DATA_OUTPUT_DUST_RUN};
        if (data[i] || sibling || dust_run || (small[i] && small_run)) {
            ret[i] = program_size[i] + /* script length */ 1 + /* amount */ 8;
        }
    }
    return ret;
}

/**
 * Bytes of the witness items of a P2WSH or tapscript spend that no verified signature check used, past
 * UNVERIFIED_WITNESS_ALLOWANCE. The witness script, a tapscript's control block and an annex are not
 * items here. Items are matched by their bytes against the signatures and keys the policy script check
 * recorded, so a copy of a verified key elsewhere in the witness counts as used. An item the script only
 * drops, or hands to a signature check that never runs, matches nothing: data dressed as signatures
 * behind a branch that is never taken counts in full.
 */
static size_t UnverifiedWitnessBytes(const CTxIn& txin, const bool taproot, const VerifiedKeys& verified)
{
    Span stack{txin.scriptWitness.stack};
    if (taproot && stack.size() >= 2 && !stack.back().empty() && stack.back()[0] == ANNEX_TAG) {
        SpanPopBack(stack);
    }
    // The script, and after it a tapscript's control block
    const size_t trailing{taproot ? 2U : 1U};
    if (stack.size() < trailing) return 0;
    size_t unverified{0};
    for (size_t i{0}; i + trailing < stack.size(); ++i) {
        if (!verified.count(stack[i])) unverified += stack[i].size();
    }
    return unverified > UNVERIFIED_WITNESS_ALLOWANCE ? unverified - UNVERIFIED_WITNESS_ALLOWANCE : 0;
}

/**
 * The unproven keys of one input's script past UNPROVEN_KEYS_PER_SCRIPT, for -rejectunprovenkeys. They are
 * counted as the unproven-pubkey rule of -rejectfakemultisig counts them: key pushes less the keys a
 * signature check can prove, or, once the scripts have run, the larger of that and the keys no verified
 * signature vouches for. A file spread over many multisig inputs leaves keys unproven in every one of
 * them, where a real spend leaves few, and the scripts that leave many (a federation, a vault with
 * recovery paths) come one or a few to a transaction.
 */
static size_t UnprovenKeysPastFloor(const CScript& script, const CScriptWitness& witness, const VerifiedKeys* verified_keys)
{
    // Each key counted here takes at least 34 bytes of script, a 33 or 65 byte push with its opcode or a
    // 32 byte push and the checksig opcode that claims it, so a shorter script cannot pass the floor.
    static constexpr size_t MIN_KEY_SCRIPT_BYTES{CPubKey::COMPRESSED_SIZE + 1};
    if (script.size() < (UNPROVEN_KEYS_PER_SCRIPT + 1) * MIN_KEY_SCRIPT_BYTES) return 0;
    const UnprovenPubkeys count{CountUnprovenPubkeys(script, &witness, verified_keys, ::g_reject_bare_envelopes)};
    const size_t static_keys{count.pubkeys > count.provable ? count.pubkeys - count.provable : 0};
    const size_t keys{verified_keys ? std::max(static_keys, count.unverified_keys) : static_keys};
    return keys > UNPROVEN_KEYS_PER_SCRIPT ? keys - UNPROVEN_KEYS_PER_SCRIPT : 0;
}

std::pair<size_t, size_t> DatacarrierBytes(const CTransaction& tx, const CCoinsViewCache& view, const std::vector<size_t>& data_outputs, const std::vector<VerifiedKeys>* verified_keys, std::vector<DatacarrierInputCache>* input_cache)
{
    std::pair<size_t, size_t> ret{0, 0};
    // A set per input or none at all. A partial one is not an observation.
    if (verified_keys && verified_keys->size() != tx.vin.size()) verified_keys = nullptr;

    // With no verified keys this is the static count: fill the cache, one entry per input. With verified
    // keys and a cache that matches the inputs, this is the recount: reuse each input's dead-branch count
    // and recompute only its unproven-pubkey part, so the dead-branch scan is not run a second time.
    const bool populate{input_cache && !verified_keys};
    const bool consume{input_cache && verified_keys && input_cache->size() == tx.vin.size()};
    if (populate) {
        input_cache->clear();
        input_cache->reserve(tx.vin.size());
    }
    // Unproven keys past each script's UNPROVEN_KEYS_PER_SCRIPT, over all inputs
    size_t unproven_keys{0};

    for (size_t i{0}; i < tx.vin.size(); ++i) {
        const CTxIn& txin = tx.vin[i];
        const CTxOut &utxo = view.AccessCoin(txin.prevout).out;
        auto[script, consensus_weight_per_byte] = GetScriptForTransactionInput(utxo.scriptPubKey, txin);
        // Recount from the verified keys only for an input whose counted script came from the witness:
        // native P2WSH, a tapscript leaf, and P2SH-wrapped P2WSH, which GetScriptForTransactionInput
        // returns with a per-byte weight of 1. The witness-based bypass lives there. A script taken from
        // the scriptSig (legacy P2SH, bare multisig, P2PKH) comes back at WITNESS_SCALE_FACTOR, and keeps
        // the static count unchanged, byte for byte.
        const VerifiedKeys* input_keys{(verified_keys && consensus_weight_per_byte == 1) ? &(*verified_keys)[i] : nullptr};
        std::pair<size_t, size_t> dcb;
        // Whether the input's script reached DatacarrierBytes's normal return. An early return has
        // already counted the witness (OPNet) or the whole script, so the witness items are not added.
        bool normal{false};
        if (populate) {
            dcb = script.DatacarrierBytes(0, &txin.scriptWitness, FollowDeadBranches(txin), /*verified_keys=*/nullptr, &normal, ::g_reject_bare_envelopes, ::g_reject_fake_multisig, ::g_permit_ln_revoke_leaf);
            input_cache->push_back({dcb.first, dcb.second, normal});
        } else if (consume) {
            const DatacarrierInputCache& c{(*input_cache)[i]};
            normal = c.normal;
            if (input_keys && c.normal) {
                // Only the unproven-pubkey part can change with the keys; the dead-branch count cannot,
                // so reuse it and recompute only the unproven part, skipping the dead-branch scan. A
                // per-input empty set is not the same as no observation here (an empty set charges every
                // counted key, nullptr charges none), so an eligible input is always recomputed, never
                // read back from c.first. c.first is passed for what it holds besides that part (the
                // budgeted bytes of LND's revocation leaf), which the keys cannot change.
                dcb = script.DatacarrierBytesReusing(0, &txin.scriptWitness, input_keys, c.first, c.second, ::g_reject_bare_envelopes, ::g_reject_fake_multisig);
            } else {
                // input_keys is set only for a witness-derived script, so this is either an input with no
                // such script (counted the same with keys or without, i.e. nullptr both times) or one that
                // took an early return the keys cannot change: the static result stands.
                dcb = {c.first, c.second};
            }
        } else {
            dcb = script.DatacarrierBytes(0, &txin.scriptWitness, FollowDeadBranches(txin), input_keys, &normal, ::g_reject_bare_envelopes, ::g_reject_fake_multisig, ::g_permit_ln_revoke_leaf);
        }
        // Only the recount knows which witness items a signature check verified. input_keys is set only
        // for a script taken from the witness, so P2WPKH and key-path spends never reach this.
        if (input_keys && normal && ::g_reject_unverified_witness) {
            int version;
            std::vector<unsigned char> program;
            const bool taproot{utxo.scriptPubKey.IsWitnessProgram(version, program) && version == 1};
            dcb.first += UnverifiedWitnessBytes(txin, taproot, *input_keys);
        }
        // An early return has counted the script whole. P2WPKH and key path spends come back as an empty
        // script here; P2PKH comes back as its scriptSig, one key and no signature check, and adds
        // nothing either.
        if (::g_reject_unproven_keys && normal) unproven_keys += UnprovenKeysPastFloor(script, txin.scriptWitness, input_keys);
        ret.first += dcb.first;
        ret.second += dcb.second;
    }
    if (unproven_keys > MAX_UNPROVEN_KEYS_PER_TX) ret.first += (unproven_keys - MAX_UNPROVEN_KEYS_PER_TX) * CPubKey::COMPRESSED_SIZE;
    if (::g_reject_bpub) ret.second += BPUBBytes(tx);
    for (size_t i{tx.vout.size()}; i; ) {
        const CTxOut& txout = tx.vout[--i];
        const auto dcb = txout.scriptPubKey.DatacarrierBytes(tx.vout.size() - i, nullptr, false, nullptr, /*reached_normal_return=*/nullptr, ::g_reject_bare_envelopes, ::g_reject_fake_multisig);
        ret.first += dcb.first;
        // An OLGA header counts its whole payload, so keep the larger figure
        ret.second += std::max(dcb.second, data_outputs[i]);
    }

    return ret;
}

int32_t CalculateExtraTxWeight(const CTransaction& tx, const CCoinsViewCache& view, const unsigned int weight_per_data_byte, const std::vector<size_t>& data_outputs)
{
    int64_t mod_weight{0};

    // Add in any extra weight for data bytes
    if (weight_per_data_byte > 1) {
        for (const CTxIn& txin : tx.vin) {
            const CTxOut &utxo = view.AccessCoin(txin.prevout).out;
            auto[script, consensus_weight_per_byte] = GetScriptForTransactionInput(utxo.scriptPubKey, txin);
            if (weight_per_data_byte > consensus_weight_per_byte) {
                const auto dcb = script.DatacarrierBytes(0, &txin.scriptWitness, FollowDeadBranches(txin), nullptr, /*reached_normal_return=*/nullptr, ::g_reject_bare_envelopes, ::g_reject_fake_multisig, ::g_permit_ln_revoke_leaf);
                mod_weight += int64_t(dcb.first + dcb.second) * (weight_per_data_byte - consensus_weight_per_byte);
            }
        }
        if (::g_reject_bpub) mod_weight += int64_t(BPUBBytes(tx)) * (weight_per_data_byte - 1);
        if (weight_per_data_byte > WITNESS_SCALE_FACTOR) {
            for (size_t i{tx.vout.size()}; i; ) {
                const CTxOut& txout = tx.vout[--i];
                const auto dcb = txout.scriptPubKey.DatacarrierBytes(tx.vout.size() - i, nullptr, false, nullptr, /*reached_normal_return=*/nullptr, ::g_reject_bare_envelopes, ::g_reject_fake_multisig);
                mod_weight += int64_t(std::max(dcb.first + dcb.second, data_outputs[i])) * (weight_per_data_byte - WITNESS_SCALE_FACTOR);
            }
        }
    }

    return int32_t(std::min(mod_weight, int64_t{std::numeric_limits<int32_t>::max()}));
}

bool g_reject_bpub{DEFAULT_REJECT_BPUB};
bool g_reject_fake_outputs{DEFAULT_REJECT_FAKE_OUTPUTS};

static bool IsBPUBHeader(const std::vector<unsigned char>& head)
{
    if (head.size() < 10) return false;
    if (std::equal(head.begin(), head.begin() + 4, "BPUB")) return head[4] == 1;
    if (head[4] != 4 && head[4] != 5) return false;
    // The body opens with a 44 byte header and fits in a block, and DEFLATE inflates at most
    // 1032 times, so the high half of its 64 bit uncompressed size is always zero.
    const uint32_t body_len{ReadBE32(head.data())};
    return body_len >= 44 && body_len <= MAX_BLOCK_SERIALIZED_SIZE && ReadBE32(head.data() + 6) == 0;
}

size_t BPUBBytes(const CTransaction& tx)
{
    // Spam can be pushed as the keys of a 1-of-N multisig, since nothing checks the other keys
    // once the last one signs. Each such multisig in the script that ends an input's witness is
    // read, with any opcodes around it, and those with the same last key are joined in input
    // order, taking each key but the last less its first and last bytes. The scripts of their
    // inputs count when the result, read from any of them, opens with a known spam header. Keys
    // are taken both as pushes of any size but OP_0, with N as any opcode valued 0x50 + N, and as
    // compressed keys with OP_N only.
    struct Multisig {
        std::vector<unsigned char> control, head;
        bool compressed_keys;
        size_t input;
    };
    std::vector<Multisig> multisigs;
    std::vector<unsigned char> push_data;
    for (size_t i{0}; i < tx.vin.size(); ++i) {
        const auto& stack{tx.vin[i].scriptWitness.stack};
        if (stack.size() < 2) continue;
        const CScript script(stack.back().begin(), stack.back().end());
        opcodetype opcode;
        for (CScript::const_iterator start{script.begin()}; script.GetOp(start, opcode);) {
            if (opcode != OP_1) continue;
            CScript::const_iterator it{start};
            Multisig multisig{{}, {}, true, i};
            size_t keys{0};
            bool parsed;
            while ((parsed = script.GetOp(it, opcode, push_data)) && opcode > OP_0 && opcode <= OP_PUSHDATA4) {
                if (keys++ && multisig.head.size() < 10 && multisig.control.size() > 2) {
                    multisig.head.insert(multisig.head.end(), multisig.control.begin() + 1, multisig.control.begin() + 1 + std::min(10 - multisig.head.size(), multisig.control.size() - 2));
                }
                multisig.compressed_keys &= push_data.size() == CPubKey::COMPRESSED_SIZE;
                multisig.control.swap(push_data);
            }
            if (!parsed || keys < 2 || static_cast<size_t>(opcode) != 0x50 + keys) continue;
            multisig.compressed_keys &= keys <= 16;
            if (!script.GetOp(it, opcode) || (opcode != OP_CHECKMULTISIG && opcode != OP_CHECKMULTISIGVERIFY)) continue;
            multisigs.push_back(std::move(multisig));
        }
    }

    std::stable_sort(multisigs.begin(), multisigs.end(), [](const Multisig& a, const Multisig& b) { return a.control < b.control; });
    std::vector<bool> spam(tx.vin.size());
    for (auto stream{multisigs.begin()}; stream != multisigs.end();) {
        const auto end{std::find_if(stream, multisigs.end(), [&](const Multisig& multisig) { return multisig.control != stream->control; })};
        // Only a multisig that adds bytes opens a header, and each opening stops at 10 bytes, so
        // no multisig is read by more than 10 openings.
        bool found{false};
        for (auto first{stream}; first != end && !found; ++first) {
            if (first->head.empty()) continue;
            std::vector<unsigned char> head, compressed_head;
            for (auto multisig{first}; multisig != end && head.size() < 10; ++multisig) {
                head.insert(head.end(), multisig->head.begin(), multisig->head.end());
            }
            for (auto multisig{first}; first->compressed_keys && multisig != end && compressed_head.size() < 10; ++multisig) {
                if (multisig->compressed_keys) compressed_head.insert(compressed_head.end(), multisig->head.begin(), multisig->head.end());
            }
            found = IsBPUBHeader(head) || IsBPUBHeader(compressed_head);
        }
        if (found) {
            for (auto multisig{stream}; multisig != end; ++multisig) spam[multisig->input] = true;
        }
        stream = end;
    }
    size_t bytes{0};
    for (size_t i{0}; i < tx.vin.size(); ++i) {
        if (spam[i]) bytes += tx.vin[i].scriptWitness.stack.back().size();
    }
    return bytes;
}
