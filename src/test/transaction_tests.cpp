// Copyright (c) 2011-2022 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <test/data/tx_invalid.json.h>
#include <test/data/tx_valid.json.h>
#include <test/util/setup_common.h>

#include <checkqueue.h>
#include <clientversion.h>
#include <consensus/amount.h>
#include <consensus/tx_check.h>
#include <consensus/tx_verify.h>
#include <consensus/validation.h>
#include <core_io.h>
#include <kernel/mempool_options.h>
#include <key.h>
#include <policy/policy.h>
#include <policy/settings.h>
#include <script/script.h>
#include <script/script_error.h>
#include <script/sigcache.h>
#include <script/sign.h>
#include <script/signingprovider.h>
#include <script/solver.h>
#include <streams.h>
#include <test/util/json.h>
#include <test/util/random.h>
#include <test/util/script.h>
#include <test/util/transaction_utils.h>
#include <util/strencodings.h>
#include <util/string.h>
#include <util/transaction_identifier.h>
#include <validation.h>

#include <functional>
#include <map>
#include <string>

#include <boost/test/unit_test.hpp>

#include <univalue.h>

using namespace util::hex_literals;
using util::SplitString;
using util::ToString;

typedef std::vector<unsigned char> valtype;

static kernel::MemPoolOptions g_mempool_opts;

static std::map<std::string, unsigned int> mapFlagNames = {
    {std::string("P2SH"), (unsigned int)SCRIPT_VERIFY_P2SH},
    {std::string("STRICTENC"), (unsigned int)SCRIPT_VERIFY_STRICTENC},
    {std::string("DERSIG"), (unsigned int)SCRIPT_VERIFY_DERSIG},
    {std::string("LOW_S"), (unsigned int)SCRIPT_VERIFY_LOW_S},
    {std::string("SIGPUSHONLY"), (unsigned int)SCRIPT_VERIFY_SIGPUSHONLY},
    {std::string("MINIMALDATA"), (unsigned int)SCRIPT_VERIFY_MINIMALDATA},
    {std::string("NULLDUMMY"), (unsigned int)SCRIPT_VERIFY_NULLDUMMY},
    {std::string("DISCOURAGE_UPGRADABLE_NOPS"), (unsigned int)SCRIPT_VERIFY_DISCOURAGE_UPGRADABLE_NOPS},
    {std::string("CLEANSTACK"), (unsigned int)SCRIPT_VERIFY_CLEANSTACK},
    {std::string("MINIMALIF"), (unsigned int)SCRIPT_VERIFY_MINIMALIF},
    {std::string("NULLFAIL"), (unsigned int)SCRIPT_VERIFY_NULLFAIL},
    {std::string("CHECKLOCKTIMEVERIFY"), (unsigned int)SCRIPT_VERIFY_CHECKLOCKTIMEVERIFY},
    {std::string("CHECKSEQUENCEVERIFY"), (unsigned int)SCRIPT_VERIFY_CHECKSEQUENCEVERIFY},
    {std::string("WITNESS"), (unsigned int)SCRIPT_VERIFY_WITNESS},
    {std::string("DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM"), (unsigned int)SCRIPT_VERIFY_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM},
    {std::string("WITNESS_PUBKEYTYPE"), (unsigned int)SCRIPT_VERIFY_WITNESS_PUBKEYTYPE},
    {std::string("CONST_SCRIPTCODE"), (unsigned int)SCRIPT_VERIFY_CONST_SCRIPTCODE},
    {std::string("TAPROOT"), (unsigned int)SCRIPT_VERIFY_TAPROOT},
    {std::string("DISCOURAGE_UPGRADABLE_PUBKEYTYPE"), (unsigned int)SCRIPT_VERIFY_DISCOURAGE_UPGRADABLE_PUBKEYTYPE},
    {std::string("DISCOURAGE_OP_SUCCESS"), (unsigned int)SCRIPT_VERIFY_DISCOURAGE_OP_SUCCESS},
    {std::string("DISCOURAGE_UPGRADABLE_TAPROOT_VERSION"), (unsigned int)SCRIPT_VERIFY_DISCOURAGE_UPGRADABLE_TAPROOT_VERSION},
    {std::string("REDUCED_DATA"), (unsigned int)REDUCED_DATA_VERIFY_FLAGS},
};

unsigned int ParseScriptFlags(std::string strFlags)
{
    unsigned int flags = SCRIPT_VERIFY_NONE;
    if (strFlags.empty() || strFlags == "NONE") return flags;

    std::vector<std::string> words = SplitString(strFlags, ',');
    for (const std::string& word : words)
    {
        if (!mapFlagNames.count(word))
            BOOST_ERROR("Bad test: unknown verification flag '" << word << "'");
        flags |= mapFlagNames[word];
    }
    return flags;
}

// Check that all flags in STANDARD_SCRIPT_VERIFY_FLAGS are present in mapFlagNames.
bool CheckMapFlagNames()
{
    unsigned int standard_flags_missing{STANDARD_SCRIPT_VERIFY_FLAGS};
    for (const auto& pair : mapFlagNames) {
        standard_flags_missing &= ~(pair.second);
    }
    return standard_flags_missing == 0;
}

std::string FormatScriptFlags(unsigned int flags)
{
    if (flags == SCRIPT_VERIFY_NONE) {
        return "";
    }
    std::string ret;
    std::map<std::string, unsigned int>::const_iterator it = mapFlagNames.begin();
    while (it != mapFlagNames.end()) {
        if (flags & it->second) {
            ret += it->first + ",";
        }
        it++;
    }
    return ret.substr(0, ret.size() - 1);
}

/*
* Check that the input scripts of a transaction are valid/invalid as expected.
*/
bool CheckTxScripts(const CTransaction& tx, const std::map<COutPoint, CScript>& map_prevout_scriptPubKeys,
    const std::map<COutPoint, int64_t>& map_prevout_values, unsigned int flags,
    const PrecomputedTransactionData& txdata, const std::string& strTest, bool expect_valid)
{
    // SCRIPT_VERIFY_UNIFIED_SIGHASH stays in the sweep. Nothing in this corpus
    // opted in, so the flag must make no difference to any of it, and sweeping
    // it here is what holds that: a change that let the new rules reach a
    // signature that did not ask for them would fail these vectors.

    bool tx_valid = true;
    ScriptError err = expect_valid ? SCRIPT_ERR_UNKNOWN_ERROR : SCRIPT_ERR_OK;
    for (unsigned int i = 0; i < tx.vin.size() && tx_valid; ++i) {
        const CTxIn input = tx.vin[i];
        const CAmount amount = map_prevout_values.count(input.prevout) ? map_prevout_values.at(input.prevout) : 0;
        try {
            tx_valid = VerifyScript(input.scriptSig, map_prevout_scriptPubKeys.at(input.prevout),
                &input.scriptWitness, flags, TransactionSignatureChecker(&tx, i, amount, txdata, MissingDataBehavior::ASSERT_FAIL), &err);
        } catch (...) {
            BOOST_ERROR("Bad test: " << strTest);
            return true; // The test format is bad and an error is thrown. Return true to silence further error.
        }
        if (expect_valid) {
            BOOST_CHECK_MESSAGE(tx_valid, strTest);
            BOOST_CHECK_MESSAGE((err == SCRIPT_ERR_OK), ScriptErrorString(err));
            err = SCRIPT_ERR_UNKNOWN_ERROR;
        }
    }
    if (!expect_valid) {
        BOOST_CHECK_MESSAGE(!tx_valid, strTest);
        BOOST_CHECK_MESSAGE((err != SCRIPT_ERR_OK), ScriptErrorString(err));
    }
    return (tx_valid == expect_valid);
}

/*
 * Trim or fill flags to make the combination valid:
 * WITNESS must be used with P2SH
 * CLEANSTACK must be used WITNESS and P2SH
 */

unsigned int TrimFlags(unsigned int flags)
{
    // WITNESS requires P2SH
    if (!(flags & SCRIPT_VERIFY_P2SH)) flags &= ~(unsigned int)SCRIPT_VERIFY_WITNESS;

    // CLEANSTACK requires WITNESS (and transitively CLEANSTACK requires P2SH)
    if (!(flags & SCRIPT_VERIFY_WITNESS)) flags &= ~(unsigned int)SCRIPT_VERIFY_CLEANSTACK;
    Assert(IsValidFlagCombination(flags));
    return flags;
}

unsigned int FillFlags(unsigned int flags)
{
    // CLEANSTACK implies WITNESS
    if (flags & SCRIPT_VERIFY_CLEANSTACK) flags |= SCRIPT_VERIFY_WITNESS;

    // WITNESS implies P2SH (and transitively CLEANSTACK implies P2SH)
    if (flags & SCRIPT_VERIFY_WITNESS) flags |= SCRIPT_VERIFY_P2SH;
    Assert(IsValidFlagCombination(flags));
    return flags;
}

// Exclude each possible script verify flag from flags. Returns a set of these flag combinations
// that are valid and without duplicates. For example: if flags=1111 and the 4 possible flags are
// 0001, 0010, 0100, and 1000, this should return the set {0111, 1011, 1101, 1110}.
// Assumes that mapFlagNames contains all script verify flags.
std::set<unsigned int> ExcludeIndividualFlags(unsigned int flags)
{
    std::set<unsigned int> flags_combos;
    for (const auto& pair : mapFlagNames) {
        const unsigned int flags_excluding_one = TrimFlags(flags & ~(pair.second));
        if (flags != flags_excluding_one) {
            flags_combos.insert(flags_excluding_one);
        }
    }
    return flags_combos;
}

BOOST_FIXTURE_TEST_SUITE(transaction_tests, BasicTestingSetup)

BOOST_AUTO_TEST_CASE(tx_valid)
{
    BOOST_CHECK_MESSAGE(CheckMapFlagNames(), "mapFlagNames is missing a script verification flag");
    // Read tests from test/data/tx_valid.json
    UniValue tests = read_json(json_tests::tx_valid);

    for (unsigned int idx = 0; idx < tests.size(); idx++) {
        const UniValue& test = tests[idx];
        std::string strTest = test.write();
        if (test[0].isArray())
        {
            if (test.size() != 3 || !test[1].isStr() || !test[2].isStr())
            {
                BOOST_ERROR("Bad test: " << strTest);
                continue;
            }

            std::map<COutPoint, CScript> mapprevOutScriptPubKeys;
            std::map<COutPoint, int64_t> mapprevOutValues;
            UniValue inputs = test[0].get_array();
            bool fValid = true;
            for (unsigned int inpIdx = 0; inpIdx < inputs.size(); inpIdx++) {
                const UniValue& input = inputs[inpIdx];
                if (!input.isArray()) {
                    fValid = false;
                    break;
                }
                const UniValue& vinput = input.get_array();
                if (vinput.size() < 3 || vinput.size() > 4)
                {
                    fValid = false;
                    break;
                }
                COutPoint outpoint{Txid::FromHex(vinput[0].get_str()).value(), uint32_t(vinput[1].getInt<int>())};
                mapprevOutScriptPubKeys[outpoint] = ParseScript(vinput[2].get_str());
                if (vinput.size() >= 4)
                {
                    mapprevOutValues[outpoint] = vinput[3].getInt<int64_t>();
                }
            }
            if (!fValid)
            {
                BOOST_ERROR("Bad test: " << strTest);
                continue;
            }

            std::string transaction = test[1].get_str();
            DataStream stream(ParseHex(transaction));
            CTransaction tx(deserialize, TX_WITH_WITNESS, stream);

            TxValidationState state;
            BOOST_CHECK_MESSAGE(CheckTransaction(tx, state), strTest);
            BOOST_CHECK(state.IsValid());

            PrecomputedTransactionData txdata(tx);
            unsigned int verify_flags = ParseScriptFlags(test[2].get_str());

            // Check that the test gives a valid combination of flags (otherwise VerifyScript will throw). Don't edit the flags.
            if (~verify_flags != FillFlags(~verify_flags)) {
                BOOST_ERROR("Bad test flags: " << strTest);
            }

            BOOST_CHECK_MESSAGE(CheckTxScripts(tx, mapprevOutScriptPubKeys, mapprevOutValues, ~verify_flags, txdata, strTest, /*expect_valid=*/true),
                                "Tx unexpectedly failed: " << strTest);

            // Backwards compatibility of script verification flags: Removing any flag(s) should not invalidate a valid transaction
            for (const auto& [name, flag] : mapFlagNames) {
                // Removing individual flags
                unsigned int flags = TrimFlags(~(verify_flags | flag));
                if (!CheckTxScripts(tx, mapprevOutScriptPubKeys, mapprevOutValues, flags, txdata, strTest, /*expect_valid=*/true)) {
                    BOOST_ERROR("Tx unexpectedly failed with flag " << name << " unset: " << strTest);
                }
                // Removing random combinations of flags
                flags = TrimFlags(~(verify_flags | (unsigned int)m_rng.randbits(mapFlagNames.size())));
                if (!CheckTxScripts(tx, mapprevOutScriptPubKeys, mapprevOutValues, flags, txdata, strTest, /*expect_valid=*/true)) {
                    BOOST_ERROR("Tx unexpectedly failed with random flags " << ToString(flags) << ": " << strTest);
                }
            }

            // Check that flags are maximal: transaction should fail if any unset flags are set.
            for (auto flags_excluding_one : ExcludeIndividualFlags(verify_flags)) {
                if (!CheckTxScripts(tx, mapprevOutScriptPubKeys, mapprevOutValues, ~flags_excluding_one, txdata, strTest, /*expect_valid=*/false)) {
                    BOOST_ERROR("Too many flags unset: " << strTest);
                }
            }
        }
    }
}

BOOST_AUTO_TEST_CASE(tx_invalid)
{
    // Read tests from test/data/tx_invalid.json
    UniValue tests = read_json(json_tests::tx_invalid);

    for (unsigned int idx = 0; idx < tests.size(); idx++) {
        const UniValue& test = tests[idx];
        std::string strTest = test.write();
        if (test[0].isArray())
        {
            if (test.size() != 3 || !test[1].isStr() || !test[2].isStr())
            {
                BOOST_ERROR("Bad test: " << strTest);
                continue;
            }

            std::map<COutPoint, CScript> mapprevOutScriptPubKeys;
            std::map<COutPoint, int64_t> mapprevOutValues;
            UniValue inputs = test[0].get_array();
            bool fValid = true;
            for (unsigned int inpIdx = 0; inpIdx < inputs.size(); inpIdx++) {
                const UniValue& input = inputs[inpIdx];
                if (!input.isArray()) {
                    fValid = false;
                    break;
                }
                const UniValue& vinput = input.get_array();
                if (vinput.size() < 3 || vinput.size() > 4)
                {
                    fValid = false;
                    break;
                }
                COutPoint outpoint{Txid::FromHex(vinput[0].get_str()).value(), uint32_t(vinput[1].getInt<int>())};
                mapprevOutScriptPubKeys[outpoint] = ParseScript(vinput[2].get_str());
                if (vinput.size() >= 4)
                {
                    mapprevOutValues[outpoint] = vinput[3].getInt<int64_t>();
                }
            }
            if (!fValid)
            {
                BOOST_ERROR("Bad test: " << strTest);
                continue;
            }

            std::string transaction = test[1].get_str();
            DataStream stream(ParseHex(transaction));
            CTransaction tx(deserialize, TX_WITH_WITNESS, stream);

            TxValidationState state;
            if (!CheckTransaction(tx, state) || state.IsInvalid()) {
                BOOST_CHECK_MESSAGE(test[2].get_str() == "BADTX", strTest);
                continue;
            }

            PrecomputedTransactionData txdata(tx);
            unsigned int verify_flags = ParseScriptFlags(test[2].get_str());

            // Check that the test gives a valid combination of flags (otherwise VerifyScript will throw). Don't edit the flags.
            if (verify_flags != FillFlags(verify_flags)) {
                BOOST_ERROR("Bad test flags: " << strTest);
            }

            // Not using FillFlags() in the main test, in order to detect invalid verifyFlags combination
            BOOST_CHECK_MESSAGE(CheckTxScripts(tx, mapprevOutScriptPubKeys, mapprevOutValues, verify_flags, txdata, strTest, /*expect_valid=*/false),
                                "Tx unexpectedly passed: " << strTest);

            // Backwards compatibility of script verification flags: Adding any flag(s) should not validate an invalid transaction
            for (const auto& [name, flag] : mapFlagNames) {
                unsigned int flags = FillFlags(verify_flags | flag);
                // Adding individual flags
                if (!CheckTxScripts(tx, mapprevOutScriptPubKeys, mapprevOutValues, flags, txdata, strTest, /*expect_valid=*/false)) {
                    BOOST_ERROR("Tx unexpectedly passed with flag " << name << " set: " << strTest);
                }
                // Adding random combinations of flags
                flags = FillFlags(verify_flags | (unsigned int)m_rng.randbits(mapFlagNames.size()));
                if (!CheckTxScripts(tx, mapprevOutScriptPubKeys, mapprevOutValues, flags, txdata, strTest, /*expect_valid=*/false)) {
                    BOOST_ERROR("Tx unexpectedly passed with random flags " << name << ": " << strTest);
                }
            }

            // Check that flags are minimal: transaction should succeed if any set flags are unset.
            for (auto flags_excluding_one : ExcludeIndividualFlags(verify_flags)) {
                if (!CheckTxScripts(tx, mapprevOutScriptPubKeys, mapprevOutValues, flags_excluding_one, txdata, strTest, /*expect_valid=*/true)) {
                    BOOST_ERROR("Too many flags set: " << strTest);
                }
            }
        }
    }
}

BOOST_AUTO_TEST_CASE(tx_no_inputs)
{
    CMutableTransaction empty;

    TxValidationState state;
    BOOST_CHECK_MESSAGE(!CheckTransaction(CTransaction(empty), state), "Transaction with no inputs should be invalid.");
    BOOST_CHECK(state.GetRejectReason() == "bad-txns-vin-empty");
}

BOOST_AUTO_TEST_CASE(tx_oversized)
{
    auto createTransaction =[](size_t payloadSize) {
        CMutableTransaction tx;
        tx.vin.resize(1);
        tx.vout.emplace_back(1, CScript() << OP_RETURN << std::vector<unsigned char>(payloadSize));
        return CTransaction(tx);
    };
    const auto maxTransactionSize = MAX_BLOCK_WEIGHT / WITNESS_SCALE_FACTOR;
    const auto oversizedTransactionBaseSize = ::GetSerializeSize(TX_NO_WITNESS(createTransaction(maxTransactionSize))) - maxTransactionSize;

    auto maxPayloadSize = maxTransactionSize - oversizedTransactionBaseSize;
    {
        TxValidationState state;
        CheckTransaction(createTransaction(maxPayloadSize), state);
        BOOST_CHECK(state.GetRejectReason() != "bad-txns-oversize");
    }

    maxPayloadSize += 1;
    {
        TxValidationState state;
        BOOST_CHECK_MESSAGE(!CheckTransaction(createTransaction(maxPayloadSize), state), "Oversized transaction should be invalid");
        BOOST_CHECK(state.GetRejectReason() == "bad-txns-oversize");
    }
}

BOOST_AUTO_TEST_CASE(basic_transaction_tests)
{
    // Random real transaction (e2769b09e784f32f62ef849763d4f45b98e07ba658647343b915ff832b110436)
    unsigned char ch[] = {0x01, 0x00, 0x00, 0x00, 0x01, 0x6b, 0xff, 0x7f, 0xcd, 0x4f, 0x85, 0x65, 0xef, 0x40, 0x6d, 0xd5, 0xd6, 0x3d, 0x4f, 0xf9, 0x4f, 0x31, 0x8f, 0xe8, 0x20, 0x27, 0xfd, 0x4d, 0xc4, 0x51, 0xb0, 0x44, 0x74, 0x01, 0x9f, 0x74, 0xb4, 0x00, 0x00, 0x00, 0x00, 0x8c, 0x49, 0x30, 0x46, 0x02, 0x21, 0x00, 0xda, 0x0d, 0xc6, 0xae, 0xce, 0xfe, 0x1e, 0x06, 0xef, 0xdf, 0x05, 0x77, 0x37, 0x57, 0xde, 0xb1, 0x68, 0x82, 0x09, 0x30, 0xe3, 0xb0, 0xd0, 0x3f, 0x46, 0xf5, 0xfc, 0xf1, 0x50, 0xbf, 0x99, 0x0c, 0x02, 0x21, 0x00, 0xd2, 0x5b, 0x5c, 0x87, 0x04, 0x00, 0x76, 0xe4, 0xf2, 0x53, 0xf8, 0x26, 0x2e, 0x76, 0x3e, 0x2d, 0xd5, 0x1e, 0x7f, 0xf0, 0xbe, 0x15, 0x77, 0x27, 0xc4, 0xbc, 0x42, 0x80, 0x7f, 0x17, 0xbd, 0x39, 0x01, 0x41, 0x04, 0xe6, 0xc2, 0x6e, 0xf6, 0x7d, 0xc6, 0x10, 0xd2, 0xcd, 0x19, 0x24, 0x84, 0x78, 0x9a, 0x6c, 0xf9, 0xae, 0xa9, 0x93, 0x0b, 0x94, 0x4b, 0x7e, 0x2d, 0xb5, 0x34, 0x2b, 0x9d, 0x9e, 0x5b, 0x9f, 0xf7, 0x9a, 0xff, 0x9a, 0x2e, 0xe1, 0x97, 0x8d, 0xd7, 0xfd, 0x01, 0xdf, 0xc5, 0x22, 0xee, 0x02, 0x28, 0x3d, 0x3b, 0x06, 0xa9, 0xd0, 0x3a, 0xcf, 0x80, 0x96, 0x96, 0x8d, 0x7d, 0xbb, 0x0f, 0x91, 0x78, 0xff, 0xff, 0xff, 0xff, 0x02, 0x8b, 0xa7, 0x94, 0x0e, 0x00, 0x00, 0x00, 0x00, 0x19, 0x76, 0xa9, 0x14, 0xba, 0xde, 0xec, 0xfd, 0xef, 0x05, 0x07, 0x24, 0x7f, 0xc8, 0xf7, 0x42, 0x41, 0xd7, 0x3b, 0xc0, 0x39, 0x97, 0x2d, 0x7b, 0x88, 0xac, 0x40, 0x94, 0xa8, 0x02, 0x00, 0x00, 0x00, 0x00, 0x19, 0x76, 0xa9, 0x14, 0xc1, 0x09, 0x32, 0x48, 0x3f, 0xec, 0x93, 0xed, 0x51, 0xf5, 0xfe, 0x95, 0xe7, 0x25, 0x59, 0xf2, 0xcc, 0x70, 0x43, 0xf9, 0x88, 0xac, 0x00, 0x00, 0x00, 0x00, 0x00};
    std::vector<unsigned char> vch(ch, ch + sizeof(ch) -1);
    DataStream stream(vch);
    CMutableTransaction tx;
    stream >> TX_WITH_WITNESS(tx);
    TxValidationState state;
    BOOST_CHECK_MESSAGE(CheckTransaction(CTransaction(tx), state) && state.IsValid(), "Simple deserialized transaction should be valid.");

    // Check that duplicate txins fail
    tx.vin.push_back(tx.vin[0]);
    BOOST_CHECK_MESSAGE(!CheckTransaction(CTransaction(tx), state) || !state.IsValid(), "Transaction with duplicate txins should be invalid.");
}

BOOST_AUTO_TEST_CASE(test_Get)
{
    FillableSigningProvider keystore;
    CCoinsView coinsDummy;
    CCoinsViewCache coins(&coinsDummy);
    std::vector<CMutableTransaction> dummyTransactions =
        SetupDummyInputs(keystore, coins, {11*CENT, 50*CENT, 21*CENT, 22*CENT});

    CMutableTransaction t1;
    t1.vin.resize(3);
    t1.vin[0].prevout.hash = dummyTransactions[0].GetHash();
    t1.vin[0].prevout.n = 1;
    t1.vin[0].scriptSig << std::vector<unsigned char>(65, 0);
    t1.vin[1].prevout.hash = dummyTransactions[1].GetHash();
    t1.vin[1].prevout.n = 0;
    t1.vin[1].scriptSig << std::vector<unsigned char>(65, 0) << std::vector<unsigned char>(33, 4);
    t1.vin[2].prevout.hash = dummyTransactions[1].GetHash();
    t1.vin[2].prevout.n = 1;
    t1.vin[2].scriptSig << std::vector<unsigned char>(65, 0) << std::vector<unsigned char>(33, 4);
    t1.vout.resize(2);
    t1.vout[0].nValue = 90*CENT;
    t1.vout[0].scriptPubKey << OP_1;

    BOOST_CHECK(AreInputsStandard(CTransaction(t1), coins));
}

static void CreateCreditAndSpend(const FillableSigningProvider& keystore, const CScript& outscript, CTransactionRef& output, CMutableTransaction& input, bool success = true)
{
    CMutableTransaction outputm;
    outputm.version = 1;
    outputm.vin.resize(1);
    outputm.vin[0].prevout.SetNull();
    outputm.vin[0].scriptSig = CScript();
    outputm.vout.resize(1);
    outputm.vout[0].nValue = 1;
    outputm.vout[0].scriptPubKey = outscript;
    DataStream ssout;
    ssout << TX_WITH_WITNESS(outputm);
    ssout >> TX_WITH_WITNESS(output);
    assert(output->vin.size() == 1);
    assert(output->vin[0] == outputm.vin[0]);
    assert(output->vout.size() == 1);
    assert(output->vout[0] == outputm.vout[0]);

    CMutableTransaction inputm;
    inputm.version = 1;
    inputm.vin.resize(1);
    inputm.vin[0].prevout.hash = output->GetHash();
    inputm.vin[0].prevout.n = 0;
    inputm.vout.resize(1);
    inputm.vout[0].nValue = 1;
    inputm.vout[0].scriptPubKey = CScript();
    SignatureData empty;
    bool ret = SignSignature(keystore, *output, inputm, 0, SIGHASH_ALL, empty);
    assert(ret == success);
    DataStream ssin;
    ssin << TX_WITH_WITNESS(inputm);
    ssin >> TX_WITH_WITNESS(input);
    assert(input.vin.size() == 1);
    assert(input.vin[0] == inputm.vin[0]);
    assert(input.vout.size() == 1);
    assert(input.vout[0] == inputm.vout[0]);
    assert(input.vin[0].scriptWitness.stack == inputm.vin[0].scriptWitness.stack);
}

static void CheckWithFlag(const CTransactionRef& output, const CMutableTransaction& input, uint32_t flags, bool success)
{
    ScriptError error;
    CTransaction inputi(input);
    bool ret = VerifyScript(inputi.vin[0].scriptSig, output->vout[0].scriptPubKey, &inputi.vin[0].scriptWitness, flags, TransactionSignatureChecker(&inputi, 0, output->vout[0].nValue, MissingDataBehavior::ASSERT_FAIL), &error);
    assert(ret == success);
}

static CScript PushAll(const std::vector<valtype>& values)
{
    CScript result;
    for (const valtype& v : values) {
        if (v.size() == 0) {
            result << OP_0;
        } else if (v.size() == 1 && v[0] >= 1 && v[0] <= 16) {
            result << CScript::EncodeOP_N(v[0]);
        } else if (v.size() == 1 && v[0] == 0x81) {
            result << OP_1NEGATE;
        } else {
            result << v;
        }
    }
    return result;
}

static void ReplaceRedeemScript(CScript& script, const CScript& redeemScript)
{
    std::vector<valtype> stack;
    EvalScript(stack, script, SCRIPT_VERIFY_STRICTENC, BaseSignatureChecker(), SigVersion::BASE);
    assert(stack.size() > 0);
    stack.back() = std::vector<unsigned char>(redeemScript.begin(), redeemScript.end());
    script = PushAll(stack);
}

BOOST_AUTO_TEST_CASE(test_big_witness_transaction)
{
    CMutableTransaction mtx;
    mtx.version = 1;

    CKey key = GenerateRandomKey(); // Need to use compressed keys in segwit or the signing will fail
    FillableSigningProvider keystore;
    BOOST_CHECK(keystore.AddKeyPubKey(key, key.GetPubKey()));
    CKeyID hash = key.GetPubKey().GetID();
    CScript scriptPubKey = CScript() << OP_0 << std::vector<unsigned char>(hash.begin(), hash.end());

    std::vector<int> sigHashes;
    sigHashes.push_back(SIGHASH_NONE | SIGHASH_ANYONECANPAY);
    sigHashes.push_back(SIGHASH_SINGLE | SIGHASH_ANYONECANPAY);
    sigHashes.push_back(SIGHASH_ALL | SIGHASH_ANYONECANPAY);
    sigHashes.push_back(SIGHASH_NONE);
    sigHashes.push_back(SIGHASH_SINGLE);
    sigHashes.push_back(SIGHASH_ALL);

    // create a big transaction of 4500 inputs signed by the same key
    for(uint32_t ij = 0; ij < 4500; ij++) {
        uint32_t i = mtx.vin.size();
        COutPoint outpoint(Txid::FromHex("0000000000000000000000000000000000000000000000000000000000000100").value(), i);

        mtx.vin.resize(mtx.vin.size() + 1);
        mtx.vin[i].prevout = outpoint;
        mtx.vin[i].scriptSig = CScript();

        mtx.vout.resize(mtx.vout.size() + 1);
        mtx.vout[i].nValue = 1000;
        mtx.vout[i].scriptPubKey = CScript() << OP_1;
    }

    // sign all inputs
    for(uint32_t i = 0; i < mtx.vin.size(); i++) {
        SignatureData empty;
        bool hashSigned = SignSignature(keystore, scriptPubKey, mtx, i, 1000, sigHashes.at(i % sigHashes.size()), empty);
        assert(hashSigned);
    }

    DataStream ssout;
    ssout << TX_WITH_WITNESS(mtx);
    CTransaction tx(deserialize, TX_WITH_WITNESS, ssout);

    // check all inputs concurrently, with the cache
    PrecomputedTransactionData txdata(tx);
    CCheckQueue<CScriptCheck> scriptcheckqueue(/*batch_size=*/128, /*worker_threads_num=*/20);
    CCheckQueueControl<CScriptCheck> control(&scriptcheckqueue);

    std::vector<Coin> coins;
    for(uint32_t i = 0; i < mtx.vin.size(); i++) {
        Coin coin;
        coin.nHeight = 1;
        coin.fCoinBase = false;
        coin.out.nValue = 1000;
        coin.out.scriptPubKey = scriptPubKey;
        coins.emplace_back(std::move(coin));
    }

    SignatureCache signature_cache{DEFAULT_SIGNATURE_CACHE_BYTES};

    for(uint32_t i = 0; i < mtx.vin.size(); i++) {
        std::vector<CScriptCheck> vChecks;
        vChecks.emplace_back(coins[tx.vin[i].prevout.n].out, tx, signature_cache, i, SCRIPT_VERIFY_P2SH | SCRIPT_VERIFY_WITNESS, false, &txdata);
        control.Add(std::move(vChecks));
    }

    bool controlCheck = !control.Complete().has_value();
    assert(controlCheck);
}

SignatureData CombineSignatures(const CMutableTransaction& input1, const CMutableTransaction& input2, const CTransactionRef tx)
{
    SignatureData sigdata;
    sigdata = DataFromTransaction(input1, 0, tx->vout[0]);
    sigdata.MergeSignatureData(DataFromTransaction(input2, 0, tx->vout[0]));
    ProduceSignature(DUMMY_SIGNING_PROVIDER, MutableTransactionSignatureCreator(input1, 0, tx->vout[0].nValue, SIGHASH_ALL), tx->vout[0].scriptPubKey, sigdata);
    return sigdata;
}

BOOST_AUTO_TEST_CASE(test_witness)
{
    FillableSigningProvider keystore, keystore2;
    CKey key1 = GenerateRandomKey();
    CKey key2 = GenerateRandomKey();
    CKey key3 = GenerateRandomKey();
    CKey key1L = GenerateRandomKey(/*compressed=*/false);
    CKey key2L = GenerateRandomKey(/*compressed=*/false);
    CPubKey pubkey1 = key1.GetPubKey();
    CPubKey pubkey2 = key2.GetPubKey();
    CPubKey pubkey3 = key3.GetPubKey();
    CPubKey pubkey1L = key1L.GetPubKey();
    CPubKey pubkey2L = key2L.GetPubKey();
    BOOST_CHECK(keystore.AddKeyPubKey(key1, pubkey1));
    BOOST_CHECK(keystore.AddKeyPubKey(key2, pubkey2));
    BOOST_CHECK(keystore.AddKeyPubKey(key1L, pubkey1L));
    BOOST_CHECK(keystore.AddKeyPubKey(key2L, pubkey2L));
    CScript scriptPubkey1, scriptPubkey2, scriptPubkey1L, scriptPubkey2L, scriptMulti;
    scriptPubkey1 << ToByteVector(pubkey1) << OP_CHECKSIG;
    scriptPubkey2 << ToByteVector(pubkey2) << OP_CHECKSIG;
    scriptPubkey1L << ToByteVector(pubkey1L) << OP_CHECKSIG;
    scriptPubkey2L << ToByteVector(pubkey2L) << OP_CHECKSIG;
    std::vector<CPubKey> oneandthree;
    oneandthree.push_back(pubkey1);
    oneandthree.push_back(pubkey3);
    scriptMulti = GetScriptForMultisig(2, oneandthree);
    BOOST_CHECK(keystore.AddCScript(scriptPubkey1));
    BOOST_CHECK(keystore.AddCScript(scriptPubkey2));
    BOOST_CHECK(keystore.AddCScript(scriptPubkey1L));
    BOOST_CHECK(keystore.AddCScript(scriptPubkey2L));
    BOOST_CHECK(keystore.AddCScript(scriptMulti));
    CScript destination_script_1, destination_script_2, destination_script_1L, destination_script_2L, destination_script_multi;
    destination_script_1 = GetScriptForDestination(WitnessV0KeyHash(pubkey1));
    destination_script_2 = GetScriptForDestination(WitnessV0KeyHash(pubkey2));
    destination_script_1L = GetScriptForDestination(WitnessV0KeyHash(pubkey1L));
    destination_script_2L = GetScriptForDestination(WitnessV0KeyHash(pubkey2L));
    destination_script_multi = GetScriptForDestination(WitnessV0ScriptHash(scriptMulti));
    BOOST_CHECK(keystore.AddCScript(destination_script_1));
    BOOST_CHECK(keystore.AddCScript(destination_script_2));
    BOOST_CHECK(keystore.AddCScript(destination_script_1L));
    BOOST_CHECK(keystore.AddCScript(destination_script_2L));
    BOOST_CHECK(keystore.AddCScript(destination_script_multi));
    BOOST_CHECK(keystore2.AddCScript(scriptMulti));
    BOOST_CHECK(keystore2.AddCScript(destination_script_multi));
    BOOST_CHECK(keystore2.AddKeyPubKey(key3, pubkey3));

    CTransactionRef output1, output2;
    CMutableTransaction input1, input2;

    // Normal pay-to-compressed-pubkey.
    CreateCreditAndSpend(keystore, scriptPubkey1, output1, input1);
    CreateCreditAndSpend(keystore, scriptPubkey2, output2, input2);
    CheckWithFlag(output1, input1, SCRIPT_VERIFY_NONE, true);
    CheckWithFlag(output1, input1, SCRIPT_VERIFY_P2SH, true);
    CheckWithFlag(output1, input1, SCRIPT_VERIFY_WITNESS | SCRIPT_VERIFY_P2SH, true);
    CheckWithFlag(output1, input1, STANDARD_SCRIPT_VERIFY_FLAGS, true);
    CheckWithFlag(output1, input2, SCRIPT_VERIFY_NONE, false);
    CheckWithFlag(output1, input2, SCRIPT_VERIFY_P2SH, false);
    CheckWithFlag(output1, input2, SCRIPT_VERIFY_WITNESS | SCRIPT_VERIFY_P2SH, false);
    CheckWithFlag(output1, input2, STANDARD_SCRIPT_VERIFY_FLAGS, false);

    // P2SH pay-to-compressed-pubkey.
    CreateCreditAndSpend(keystore, GetScriptForDestination(ScriptHash(scriptPubkey1)), output1, input1);
    CreateCreditAndSpend(keystore, GetScriptForDestination(ScriptHash(scriptPubkey2)), output2, input2);
    ReplaceRedeemScript(input2.vin[0].scriptSig, scriptPubkey1);
    CheckWithFlag(output1, input1, SCRIPT_VERIFY_NONE, true);
    CheckWithFlag(output1, input1, SCRIPT_VERIFY_P2SH, true);
    CheckWithFlag(output1, input1, SCRIPT_VERIFY_WITNESS | SCRIPT_VERIFY_P2SH, true);
    CheckWithFlag(output1, input1, STANDARD_SCRIPT_VERIFY_FLAGS, true);
    CheckWithFlag(output1, input2, SCRIPT_VERIFY_NONE, true);
    CheckWithFlag(output1, input2, SCRIPT_VERIFY_P2SH, false);
    CheckWithFlag(output1, input2, SCRIPT_VERIFY_WITNESS | SCRIPT_VERIFY_P2SH, false);
    CheckWithFlag(output1, input2, STANDARD_SCRIPT_VERIFY_FLAGS, false);

    // Witness pay-to-compressed-pubkey (v0).
    CreateCreditAndSpend(keystore, destination_script_1, output1, input1);
    CreateCreditAndSpend(keystore, destination_script_2, output2, input2);
    CheckWithFlag(output1, input1, SCRIPT_VERIFY_NONE, true);
    CheckWithFlag(output1, input1, SCRIPT_VERIFY_P2SH, true);
    CheckWithFlag(output1, input1, SCRIPT_VERIFY_WITNESS | SCRIPT_VERIFY_P2SH, true);
    CheckWithFlag(output1, input1, STANDARD_SCRIPT_VERIFY_FLAGS, true);
    CheckWithFlag(output1, input2, SCRIPT_VERIFY_NONE, true);
    CheckWithFlag(output1, input2, SCRIPT_VERIFY_P2SH, true);
    CheckWithFlag(output1, input2, SCRIPT_VERIFY_WITNESS | SCRIPT_VERIFY_P2SH, false);
    CheckWithFlag(output1, input2, STANDARD_SCRIPT_VERIFY_FLAGS, false);

    // P2SH witness pay-to-compressed-pubkey (v0).
    CreateCreditAndSpend(keystore, GetScriptForDestination(ScriptHash(destination_script_1)), output1, input1);
    CreateCreditAndSpend(keystore, GetScriptForDestination(ScriptHash(destination_script_2)), output2, input2);
    ReplaceRedeemScript(input2.vin[0].scriptSig, destination_script_1);
    CheckWithFlag(output1, input1, SCRIPT_VERIFY_NONE, true);
    CheckWithFlag(output1, input1, SCRIPT_VERIFY_P2SH, true);
    CheckWithFlag(output1, input1, SCRIPT_VERIFY_WITNESS | SCRIPT_VERIFY_P2SH, true);
    CheckWithFlag(output1, input1, STANDARD_SCRIPT_VERIFY_FLAGS, true);
    CheckWithFlag(output1, input2, SCRIPT_VERIFY_NONE, true);
    CheckWithFlag(output1, input2, SCRIPT_VERIFY_P2SH, true);
    CheckWithFlag(output1, input2, SCRIPT_VERIFY_WITNESS | SCRIPT_VERIFY_P2SH, false);
    CheckWithFlag(output1, input2, STANDARD_SCRIPT_VERIFY_FLAGS, false);

    // Normal pay-to-uncompressed-pubkey.
    CreateCreditAndSpend(keystore, scriptPubkey1L, output1, input1);
    CreateCreditAndSpend(keystore, scriptPubkey2L, output2, input2);
    CheckWithFlag(output1, input1, SCRIPT_VERIFY_NONE, true);
    CheckWithFlag(output1, input1, SCRIPT_VERIFY_P2SH, true);
    CheckWithFlag(output1, input1, SCRIPT_VERIFY_WITNESS | SCRIPT_VERIFY_P2SH, true);
    CheckWithFlag(output1, input1, STANDARD_SCRIPT_VERIFY_FLAGS, true);
    CheckWithFlag(output1, input2, SCRIPT_VERIFY_NONE, false);
    CheckWithFlag(output1, input2, SCRIPT_VERIFY_P2SH, false);
    CheckWithFlag(output1, input2, SCRIPT_VERIFY_WITNESS | SCRIPT_VERIFY_P2SH, false);
    CheckWithFlag(output1, input2, STANDARD_SCRIPT_VERIFY_FLAGS, false);

    // P2SH pay-to-uncompressed-pubkey.
    CreateCreditAndSpend(keystore, GetScriptForDestination(ScriptHash(scriptPubkey1L)), output1, input1);
    CreateCreditAndSpend(keystore, GetScriptForDestination(ScriptHash(scriptPubkey2L)), output2, input2);
    ReplaceRedeemScript(input2.vin[0].scriptSig, scriptPubkey1L);
    CheckWithFlag(output1, input1, SCRIPT_VERIFY_NONE, true);
    CheckWithFlag(output1, input1, SCRIPT_VERIFY_P2SH, true);
    CheckWithFlag(output1, input1, SCRIPT_VERIFY_WITNESS | SCRIPT_VERIFY_P2SH, true);
    CheckWithFlag(output1, input1, STANDARD_SCRIPT_VERIFY_FLAGS, true);
    CheckWithFlag(output1, input2, SCRIPT_VERIFY_NONE, true);
    CheckWithFlag(output1, input2, SCRIPT_VERIFY_P2SH, false);
    CheckWithFlag(output1, input2, SCRIPT_VERIFY_WITNESS | SCRIPT_VERIFY_P2SH, false);
    CheckWithFlag(output1, input2, STANDARD_SCRIPT_VERIFY_FLAGS, false);

    // Signing disabled for witness pay-to-uncompressed-pubkey (v1).
    CreateCreditAndSpend(keystore, destination_script_1L, output1, input1, false);
    CreateCreditAndSpend(keystore, destination_script_2L, output2, input2, false);

    // Signing disabled for P2SH witness pay-to-uncompressed-pubkey (v1).
    CreateCreditAndSpend(keystore, GetScriptForDestination(ScriptHash(destination_script_1L)), output1, input1, false);
    CreateCreditAndSpend(keystore, GetScriptForDestination(ScriptHash(destination_script_2L)), output2, input2, false);

    // Normal 2-of-2 multisig
    CreateCreditAndSpend(keystore, scriptMulti, output1, input1, false);
    CheckWithFlag(output1, input1, SCRIPT_VERIFY_NONE, false);
    CreateCreditAndSpend(keystore2, scriptMulti, output2, input2, false);
    CheckWithFlag(output2, input2, SCRIPT_VERIFY_NONE, false);
    BOOST_CHECK(*output1 == *output2);
    UpdateInput(input1.vin[0], CombineSignatures(input1, input2, output1));
    CheckWithFlag(output1, input1, STANDARD_SCRIPT_VERIFY_FLAGS, true);

    // P2SH 2-of-2 multisig
    CreateCreditAndSpend(keystore, GetScriptForDestination(ScriptHash(scriptMulti)), output1, input1, false);
    CheckWithFlag(output1, input1, SCRIPT_VERIFY_NONE, true);
    CheckWithFlag(output1, input1, SCRIPT_VERIFY_P2SH, false);
    CreateCreditAndSpend(keystore2, GetScriptForDestination(ScriptHash(scriptMulti)), output2, input2, false);
    CheckWithFlag(output2, input2, SCRIPT_VERIFY_NONE, true);
    CheckWithFlag(output2, input2, SCRIPT_VERIFY_P2SH, false);
    BOOST_CHECK(*output1 == *output2);
    UpdateInput(input1.vin[0], CombineSignatures(input1, input2, output1));
    CheckWithFlag(output1, input1, SCRIPT_VERIFY_P2SH, true);
    CheckWithFlag(output1, input1, STANDARD_SCRIPT_VERIFY_FLAGS, true);

    // Witness 2-of-2 multisig
    CreateCreditAndSpend(keystore, destination_script_multi, output1, input1, false);
    CheckWithFlag(output1, input1, SCRIPT_VERIFY_NONE, true);
    CheckWithFlag(output1, input1, SCRIPT_VERIFY_P2SH | SCRIPT_VERIFY_WITNESS, false);
    CreateCreditAndSpend(keystore2, destination_script_multi, output2, input2, false);
    CheckWithFlag(output2, input2, SCRIPT_VERIFY_NONE, true);
    CheckWithFlag(output2, input2, SCRIPT_VERIFY_P2SH | SCRIPT_VERIFY_WITNESS, false);
    BOOST_CHECK(*output1 == *output2);
    UpdateInput(input1.vin[0], CombineSignatures(input1, input2, output1));
    CheckWithFlag(output1, input1, SCRIPT_VERIFY_P2SH | SCRIPT_VERIFY_WITNESS, true);
    CheckWithFlag(output1, input1, STANDARD_SCRIPT_VERIFY_FLAGS, true);

    // P2SH witness 2-of-2 multisig
    CreateCreditAndSpend(keystore, GetScriptForDestination(ScriptHash(destination_script_multi)), output1, input1, false);
    CheckWithFlag(output1, input1, SCRIPT_VERIFY_P2SH, true);
    CheckWithFlag(output1, input1, SCRIPT_VERIFY_P2SH | SCRIPT_VERIFY_WITNESS, false);
    CreateCreditAndSpend(keystore2, GetScriptForDestination(ScriptHash(destination_script_multi)), output2, input2, false);
    CheckWithFlag(output2, input2, SCRIPT_VERIFY_P2SH, true);
    CheckWithFlag(output2, input2, SCRIPT_VERIFY_P2SH | SCRIPT_VERIFY_WITNESS, false);
    BOOST_CHECK(*output1 == *output2);
    UpdateInput(input1.vin[0], CombineSignatures(input1, input2, output1));
    CheckWithFlag(output1, input1, SCRIPT_VERIFY_P2SH | SCRIPT_VERIFY_WITNESS, true);
    CheckWithFlag(output1, input1, STANDARD_SCRIPT_VERIFY_FLAGS, true);
}

BOOST_AUTO_TEST_CASE(test_IsStandard)
{
    FillableSigningProvider keystore;
    CCoinsView coinsDummy;
    CCoinsViewCache coins(&coinsDummy);
    std::vector<CMutableTransaction> dummyTransactions =
        SetupDummyInputs(keystore, coins, {11*CENT, 50*CENT, 21*CENT, 22*CENT});

    CMutableTransaction t;
    t.vin.resize(1);
    t.vin[0].prevout.hash = dummyTransactions[0].GetHash();
    t.vin[0].prevout.n = 1;
    t.vin[0].scriptSig << std::vector<unsigned char>(65, 0);
    t.vout.resize(1);
    t.vout[0].nValue = 90*CENT;
    CKey key = GenerateRandomKey();
    t.vout[0].scriptPubKey = GetScriptForDestination(PKHash(key.GetPubKey()));

    g_mempool_opts.permit_bare_pubkey = true;

    constexpr auto CheckIsStandard = [](const auto& t) {
        std::string reason;
        BOOST_CHECK(IsStandardTx(CTransaction{t}, g_mempool_opts, reason));
        BOOST_CHECK(reason.empty());
    };
    constexpr auto CheckIsNotStandard = [](const auto& t, const std::string& reason_in) {
        std::string reason;
        BOOST_CHECK(!IsStandardTx(CTransaction{t}, g_mempool_opts, reason));
        BOOST_CHECK_EQUAL(reason_in, reason);
    };

    CheckIsStandard(t);

    g_mempool_opts.permitephemeral_anchor = true;
    g_mempool_opts.permitephemeral_dust = true;
    g_mempool_opts.permitephemeral_send = true;

    // Check dust with default relay fee:
    CAmount nDustThreshold = 182 * g_mempool_opts.dust_relay_feerate.GetFeePerK() / 1000;
    BOOST_CHECK_EQUAL(nDustThreshold, 546);

    // Add dust outputs up to allowed maximum, still standard!
    for (size_t i{0}; i < MAX_DUST_OUTPUTS_PER_TX; ++i) {
        t.vout.emplace_back(0, t.vout[0].scriptPubKey);
        CheckIsStandard(t);
    }

    // dust:
    t.vout[0].nValue = nDustThreshold - 1;
    CheckIsNotStandard(t, "dust");
    // not dust:
    t.vout[0].nValue = nDustThreshold;
    CheckIsStandard(t);

    // Disallowed version
    t.version = std::numeric_limits<uint32_t>::max();
    CheckIsNotStandard(t, "version");

    t.version = 0;
    CheckIsNotStandard(t, "version");

    t.version = TX_MAX_STANDARD_VERSION + 1;
    CheckIsNotStandard(t, "version");

    // Allowed version
    t.version = 1;
    CheckIsStandard(t);

    t.version = 2;
    CheckIsStandard(t);

    // Check dust with odd relay fee to verify rounding:
    // nDustThreshold = 182 * 3702 / 1000
    g_mempool_opts.dust_relay_feerate = CFeeRate(3702);
    // dust:
    t.vout[0].nValue = 674 - 1;
    CheckIsNotStandard(t, "dust");
    // not dust:
    t.vout[0].nValue = 674;
    CheckIsStandard(t);
    g_mempool_opts.dust_relay_feerate = CFeeRate{DUST_RELAY_TX_FEE};

    t.vout[0].scriptPubKey = CScript() << OP_1;
    CheckIsNotStandard(t, "scriptpubkey");

    // Test rejectparasites
    t.vout[0].scriptPubKey = CScript() << OP_RETURN;
    t.vout.emplace_back(674, GetScriptForDestination(PKHash(key.GetPubKey())));
    t.nLockTime = 21;
    g_mempool_opts.reject_parasites = false;
    CheckIsStandard(t);
    g_mempool_opts.reject_parasites = true;
    CheckIsNotStandard(t, "parasite-cat21");
    t.nLockTime = 0;
    CheckIsStandard(t);
    g_mempool_opts.reject_parasites = false;

    // Test rejecttokens
    t.vout[0].scriptPubKey = CScript() << OP_RETURN << OP_13 << OP_FALSE;
    g_mempool_opts.reject_tokens = false;
    CheckIsStandard(t);
    g_mempool_opts.reject_tokens = true;
    CheckIsNotStandard(t, "tokens-runes");
    // At least one data push is needed after OP_13 to match
    t.vout[0].scriptPubKey = CScript() << OP_RETURN << OP_13;
    CheckIsStandard(t);

    // Test rejecttokens catching a Counterparty issuance, an asset protocol whose issuance is
    // what anchors the Stamps overlay protocols. Payload and input txid are from mainnet
    // transaction 92df895bbf715316fee36cb536453fcd509dc80569afee6dce9e8203ad51de15.
    const Txid dummy_txid{t.vin[0].prevout.hash};
    const Txid cntrprty_txid{*Txid::FromHex("e915fa8be0a5d25c4327d056a54bbed7051f6ecf850993994741645012bb0e6b")};
    t.vout[0].scriptPubKey = CScript() << OP_RETURN << "dfa3af7889188ce8034d69efcf5a63a82d6290bbbc54572b93657db6f7d83d"_hex;
    t.vin[0].prevout.hash = cntrprty_txid;
    CheckIsNotStandard(t, "tokens-counterparty");
    // The payload is obfuscated with the first input's txid, so it only decodes against that input
    t.vin[0].prevout.hash = dummy_txid;
    CheckIsStandard(t);
    // A payload too short to hold the magic is not a Counterparty message
    t.vin[0].prevout.hash = cntrprty_txid;
    t.vout[0].scriptPubKey = CScript() << OP_RETURN << "dfa3af7889188c"_hex;
    CheckIsStandard(t);
    // Every datacarrier output is checked, not just the one the keystream is derived on
    t.vout[0].scriptPubKey = CScript() << OP_RETURN << "dfa3af7889188ce8034d69efcf5a63a82d6290bbbc54572b93657db6f7d83d"_hex;
    t.vout.emplace_back(0, CScript() << OP_RETURN << "dfa3af7889188c"_hex);
    CheckIsNotStandard(t, "tokens-counterparty");
    t.vout.pop_back();
    g_mempool_opts.reject_tokens = false;
    CheckIsStandard(t);
    g_mempool_opts.reject_tokens = true;
    t.vin[0].prevout.hash = dummy_txid;

    // The token messages below run to 76 bytes of data, so they are checked at Knots' 83-byte
    // -datacarriersize; at Plumb's 42 the longer ones are refused for their size before the
    // filter reads them.
    g_mempool_opts.max_datacarrier_bytes = 83;

    // Test rejecttokens catching a JSON token mint, as written on mainnet in transaction
    // 715863e04b618a6818eaec826b8ea900a75a43a5c22859c6b408c68246c4ebcb
    const auto json_mint{"7b2270223a2269636f2d3230222c226f70223a226d696e74222c227469636b223a224c454146227d"_hex};
    const auto json = [](std::string_view s) { return std::vector<unsigned char>(s.begin(), s.end()); };
    t.vout[0].scriptPubKey = CScript() << OP_RETURN << json_mint;
    g_mempool_opts.reject_tokens = false;
    CheckIsStandard(t);
    g_mempool_opts.reject_tokens = true;
    CheckIsNotStandard(t, "tokens-json");
    // Split across two pushes, and with pushnums before or after it
    t.vout[0].scriptPubKey = CScript() << OP_RETURN << std::span{json_mint}.first(10) << std::span{json_mint}.subspan(10);
    CheckIsNotStandard(t, "tokens-json");
    t.vout[0].scriptPubKey = CScript() << OP_RETURN << OP_1 << json_mint;
    CheckIsNotStandard(t, "tokens-json");
    t.vout[0].scriptPubKey = CScript() << OP_RETURN << json_mint << OP_1;
    CheckIsNotStandard(t, "tokens-json");
    // A valid first push followed by anything still counts
    t.vout[0].scriptPubKey = CScript() << OP_RETURN << json_mint << json("x");
    CheckIsNotStandard(t, "tokens-json");
    // In a PUSHDATA1 push, as longer messages are: a brc-20 swap from mainnet transaction
    // 734aee8db6ee96810486d156cc48d82257e1cd11c97591febfb1dd2d083e9711. BRC-20 itself uses
    // inscriptions, but some OP_RETURN messages name it in "p" too.
    const auto long_swap{"7b2270223a226272632d3230222c226f70223a2273776170222c22696e6974223a224f5051542c4c4f4c222c22616d74223a223531392e3532333636303931222c226c6f636b223a31333333377d"_hex};
    BOOST_CHECK_GE(long_swap.size(), 76U);
    t.vout[0].scriptPubKey = CScript() << OP_RETURN << long_swap;
    BOOST_CHECK_EQUAL(t.vout[0].scriptPubKey[1], OP_PUSHDATA1);
    CheckIsNotStandard(t, "tokens-json");
    // Whitespace and a byte order mark in front, duplicate keys, an escaped key, invalid UTF-8,
    // trailing bytes
    for (const std::string_view s : {" \n{\"p\":\"brc-20\",\"op\":\"transfer\"}", "\xEF\xBB\xBF{\"p\":\"ico-20\",\"op\":\"mint\"}",
                                     R"({"p":0,"p":"ico-20","op":"mint","tick":"LEAF"})", "{\"\\u0070\":\"ico-20\",\"op\":\"mint\"}",
                                     "{\"op\":\"\xff\",\"p\":\"ico-20\"}", R"({"p":"ico-20","op":"mint"}x)",
                                     R"({"op":"mint","amt":[1,{"a":"}"}],"p":"crc-20"})"}) {
        t.vout[0].scriptPubKey = CScript() << OP_RETURN << json(s);
        CheckIsNotStandard(t, "tokens-json");
    }
    // Not a token message: no "p" member with a string value at the top level, or not an object
    for (const std::string_view s : {R"({"op":"mint","tick":"LEAF"})", R"({"p":1})", R"([{"p":"brc-20"}])",
                                     R"({"x":{"p":"brc-20"}})", R"({})", R"({"p":"ico-20)", R"({"p" "ico-20"})", "{"}) {
        t.vout[0].scriptPubKey = CScript() << OP_RETURN << json(s);
        CheckIsStandard(t);
    }
    // Binary data that begins with '{' (mainnet transaction
    // 444c708b2b6e41d170d37ad9dbbdd2e7d2e942072be27f398b347b830c9a2255)
    t.vout[0].scriptPubKey = CScript() << OP_RETURN << "7ba0149edc5646e8b3385eb62c9d2dbe"_hex;
    CheckIsStandard(t);

    // Test rejecttokens catching an Omni Layer simple send (mainnet transaction
    // 7134e618c5970bc3d7346cb4dce83aaf081213c122601caa8e64ff5e32296f38)
    const auto omni_send{"6f6d6e690000000000000003000000000000009d"_hex};
    t.vout[0].scriptPubKey = CScript() << OP_RETURN << omni_send;
    CheckIsNotStandard(t, "tokens-omni");
    g_mempool_opts.reject_tokens = false;
    CheckIsStandard(t);
    g_mempool_opts.reject_tokens = true;
    // Plumb's -rejecttokenmessages=0 lets JSON and Omni token messages through, while -rejecttokens
    // still refuses Runes
    g_mempool_opts.reject_token_messages = false;
    CheckIsStandard(t);
    t.vout[0].scriptPubKey = CScript() << OP_RETURN << json_mint;
    CheckIsStandard(t);
    t.vout[0].scriptPubKey = CScript() << OP_RETURN << OP_13 << OP_FALSE;
    CheckIsNotStandard(t, "tokens-runes");
    g_mempool_opts.reject_token_messages = true;
    t.vout[0].scriptPubKey = CScript() << OP_RETURN << omni_send;
    // Omni Core skips pushnums, wants the marker at the start of the first data push, and reads the
    // version and type from all the pushes joined
    t.vout[0].scriptPubKey = CScript() << OP_RETURN << OP_1 << omni_send;
    CheckIsNotStandard(t, "tokens-omni");
    t.vout[0].scriptPubKey = CScript() << OP_RETURN << std::span{omni_send}.first(4) << std::span{omni_send}.subspan(4);
    CheckIsNotStandard(t, "tokens-omni");
    t.vout[0].scriptPubKey = CScript() << OP_RETURN << std::span{omni_send}.first(2) << std::span{omni_send}.subspan(2);
    CheckIsStandard(t);
    t.vout[0].scriptPubKey = CScript() << OP_RETURN << OP_0 << omni_send;
    CheckIsStandard(t);
    // Text that starts with "omni", and a marker too short to hold a version and type
    t.vout[0].scriptPubKey = CScript() << OP_RETURN << json("omnibus note");
    CheckIsStandard(t);
    t.vout[0].scriptPubKey = CScript() << OP_RETURN << "6f6d6e69000000"_hex;
    CheckIsStandard(t);
    // A second OP_RETURN output is refused before either one is read, so a peer can make the
    // filter read one OP_RETURN script per transaction
    t.vout[0].scriptPubKey = CScript() << OP_RETURN << json_mint;
    const CTxOut second_op_return{t.vout[0]};
    t.vout.insert(t.vout.begin(), second_op_return);
    CheckIsNotStandard(t, "multi-op-return");
    t.vout.erase(t.vout.begin());
    CheckIsNotStandard(t, "tokens-json");
    // An RPC caller that ignores multi-op-return gets every OP_RETURN output read: a token message
    // in the second one is still refused, and two plain memos pass
    {
        const ignore_rejects_type ignore_multi{"multi-op-return"};
        std::string reason;
        t.vout.insert(t.vout.begin(), CTxOut{0, CScript() << OP_RETURN << json("memo")});
        BOOST_CHECK(!IsStandardTx(CTransaction{t}, g_mempool_opts, reason, ignore_multi));
        BOOST_CHECK_EQUAL(reason, "tokens-json");
        t.vout[1].scriptPubKey = CScript() << OP_RETURN << json("memo");
        reason.clear();
        BOOST_CHECK(IsStandardTx(CTransaction{t}, g_mempool_opts, reason, ignore_multi));
        BOOST_CHECK(reason.empty());
        t.vout.erase(t.vout.begin());
    }
    g_mempool_opts.max_datacarrier_bytes = MAX_OP_RETURN_RELAY;

    // Test rejecttokens applying to OLGA
    const auto olga_header = CScript() << OP_0 << "003e7374616d703a000000000000000000000000000000000000000000000000"_hex;
    t.vout[0].scriptPubKey = olga_header;
    t.vout.resize(1);
    // Missing a second output, so not OLGA
    CheckIsStandard(t);
    t.vout.emplace_back(1000, olga_header);
    CheckIsNotStandard(t, "tokens-olga");
    t.vout.emplace_back(1000, olga_header);
    CheckIsNotStandard(t, "tokens-olga");
    g_mempool_opts.reject_tokens = false;
    CheckIsStandard(t);
    t.vout.resize(1);

    // MAX_OP_RETURN_RELAY-byte TxoutType::NULL_DATA (standard)
    g_mempool_opts.permitbaredatacarrier = true;
    t.vout[0].scriptPubKey = CScript() << OP_RETURN;
    while (t.vout[0].scriptPubKey.size() < MAX_OP_RETURN_RELAY) {
        t.vout[0].scriptPubKey << OP_0;
    }
    BOOST_CHECK_EQUAL(MAX_OP_RETURN_RELAY, t.vout[0].scriptPubKey.size());
    CheckIsStandard(t);

    // MAX_OP_RETURN_RELAY+1-byte TxoutType::NULL_DATA (non-standard)
    t.vout[0].scriptPubKey << OP_0;
    BOOST_CHECK_EQUAL(MAX_OP_RETURN_RELAY + 1, t.vout[0].scriptPubKey.size());
    CheckIsNotStandard(t, "scriptpubkey");

    // Data payload can be encoded in any way...
    t.vout[0].scriptPubKey = CScript() << OP_RETURN << ""_hex;
    CheckIsStandard(t);
    t.vout[0].scriptPubKey = CScript() << OP_RETURN << "00"_hex << "01"_hex;
    CheckIsStandard(t);
    // OP_RESERVED *is* considered to be a PUSHDATA type opcode by IsPushOnly()!
    t.vout[0].scriptPubKey = CScript() << OP_RETURN << OP_RESERVED << -1 << 0 << "01"_hex << 2 << 3 << 4 << 5 << 6 << 7 << 8 << 9 << 10 << 11 << 12 << 13 << 14 << 15 << 16;
    CheckIsStandard(t);
    t.vout[0].scriptPubKey = CScript() << OP_RETURN << 0 << "01"_hex << 2 << "ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff"_hex;
    CheckIsStandard(t);

    // ...so long as it only contains PUSHDATA's
    t.vout[0].scriptPubKey = CScript() << OP_RETURN << OP_RETURN;
    CheckIsNotStandard(t, "scriptpubkey");

    // TxoutType::NULL_DATA w/o PUSHDATA
    t.vout.resize(1);
    t.vout[0].scriptPubKey = CScript() << OP_RETURN;
    CheckIsStandard(t);

    // Only one TxoutType::NULL_DATA permitted in all cases
    t.vout.resize(2);
    t.vout[0].scriptPubKey = CScript() << OP_RETURN << "04678afdb0fe5548271967f1a67130b7105cd6a828e03909a67962e0ea1f61deb649f6bc3f4cef38"_hex;
    t.vout[0].nValue = 0;
    t.vout[1].scriptPubKey = CScript() << OP_RETURN << "04678afdb0fe5548271967f1a67130b7105cd6a828e03909a67962e0ea1f61deb649f6bc3f4cef38"_hex;
    t.vout[1].nValue = 0;
    CheckIsNotStandard(t, "multi-op-return");

    t.vout[0].scriptPubKey = CScript() << OP_RETURN << "04678afdb0fe5548271967f1a67130b7105cd6a828e03909a67962e0ea1f61deb649f6bc3f4cef38"_hex;
    t.vout[1].scriptPubKey = CScript() << OP_RETURN;
    CheckIsNotStandard(t, "multi-op-return");

    t.vout[0].scriptPubKey = CScript() << OP_RETURN;
    t.vout[1].scriptPubKey = CScript() << OP_RETURN;
    CheckIsNotStandard(t, "multi-op-return");

    // Test permitbaredatacarrier
    g_mempool_opts.permitbaredatacarrier = false;
    t.vout[1].scriptPubKey = GetScriptForDestination(PKHash(key.GetPubKey()));
    t.vout[1].nValue = COIN;
    CheckIsStandard(t);
    t.vout.resize(1);
    CheckIsNotStandard(t, "bare-datacarrier");
    g_mempool_opts.permitbaredatacarrier = true;
    CheckIsStandard(t);

    // Check large scriptSig (non-standard if size is >1650 bytes)
    t.vout.resize(1);
    t.vout[0].nValue = MAX_MONEY;
    t.vout[0].scriptPubKey = GetScriptForDestination(PKHash(key.GetPubKey()));
    // OP_PUSHDATA2 with len (3 bytes) + data (1647 bytes) = 1650 bytes
    t.vin[0].scriptSig = CScript() << std::vector<unsigned char>(1647, 0); // 1650
    CheckIsStandard(t);

    t.vin[0].scriptSig = CScript() << std::vector<unsigned char>(1648, 0); // 1651
    CheckIsNotStandard(t, "scriptsig-size");

    // Check scriptSig format (non-standard if there are any other ops than just PUSHs)
    t.vin[0].scriptSig = CScript()
        << OP_TRUE << OP_0 << OP_1NEGATE << OP_16 // OP_n (single byte pushes: n = 1, 0, -1, 16)
        << std::vector<unsigned char>(75, 0)      // OP_PUSHx [...x bytes...]
        << std::vector<unsigned char>(235, 0)     // OP_PUSHDATA1 x [...x bytes...]
        << std::vector<unsigned char>(1234, 0)    // OP_PUSHDATA2 x [...x bytes...]
        << OP_9;
    CheckIsStandard(t);

    const std::vector<unsigned char> non_push_ops = { // arbitrary set of non-push operations
        OP_NOP, OP_VERIFY, OP_IF, OP_ROT, OP_3DUP, OP_SIZE, OP_EQUAL, OP_ADD, OP_SUB,
        OP_HASH256, OP_CODESEPARATOR, OP_CHECKSIG, OP_CHECKLOCKTIMEVERIFY };

    CScript::const_iterator pc = t.vin[0].scriptSig.begin();
    while (pc < t.vin[0].scriptSig.end()) {
        opcodetype opcode;
        CScript::const_iterator prev_pc = pc;
        t.vin[0].scriptSig.GetOp(pc, opcode); // advance to next op
        // for the sake of simplicity, we only replace single-byte push operations
        if (opcode >= 1 && opcode <= OP_PUSHDATA4)
            continue;

        int index = prev_pc - t.vin[0].scriptSig.begin();
        unsigned char orig_op = *prev_pc; // save op
        // replace current push-op with each non-push-op
        for (auto op : non_push_ops) {
            t.vin[0].scriptSig[index] = op;
            CheckIsNotStandard(t, "scriptsig-not-pushonly");
        }
        t.vin[0].scriptSig[index] = orig_op; // restore op
        CheckIsStandard(t);
    }

    // Check tx-size (non-standard if transaction weight is > MAX_STANDARD_TX_WEIGHT)
    t.vin.clear();
    t.vin.resize(2438); // size per input (empty scriptSig): 41 bytes
    t.vout[0].scriptPubKey = CScript() << OP_RETURN << std::vector<unsigned char>(19, 0); // output size: 30 bytes
    // tx header:                12 bytes =>     48 weight units
    // 2438 inputs: 2438*41 = 99958 bytes => 399832 weight units
    //    1 output:              30 bytes =>    120 weight units
    //                      ======================================
    //                                total: 400000 weight units
    BOOST_CHECK_EQUAL(GetTransactionWeight(CTransaction(t)), 400000);
    CheckIsStandard(t);

    // increase output size by one byte, so we end up with 400004 weight units
    t.vout[0].scriptPubKey = CScript() << OP_RETURN << std::vector<unsigned char>(20, 0); // output size: 31 bytes
    BOOST_CHECK_EQUAL(GetTransactionWeight(CTransaction(t)), 400004);
    CheckIsNotStandard(t, "tx-size");

    // Check bare multisig (standard if policy flag g_bare_multi is set)
    g_mempool_opts.permit_bare_multisig = true;
    t.vout[0].scriptPubKey = GetScriptForMultisig(1, {key.GetPubKey()}); // simple 1-of-1
    t.vin.resize(1);
    t.vin[0].scriptSig = CScript() << std::vector<unsigned char>(65, 0);
    CheckIsStandard(t);

    g_mempool_opts.permit_bare_multisig = false;
    CheckIsNotStandard(t, "bare-multisig");
    g_mempool_opts.permit_bare_multisig = true;

    // Add dust outputs up to allowed maximum
    assert(t.vout.size() == 1);
    t.vout.insert(t.vout.end(), MAX_DUST_OUTPUTS_PER_TX, {0, t.vout[0].scriptPubKey});

    // Check compressed P2PK outputs dust threshold (must have leading 02 or 03)
    t.vout[0].scriptPubKey = CScript() << std::vector<unsigned char>(33, 0x02) << OP_CHECKSIG;
    t.vout[0].nValue = 576;
    CheckIsStandard(t);
    t.vout[0].nValue = 575;
    CheckIsNotStandard(t, "dust");

    // Check uncompressed P2PK outputs dust threshold (must have leading 04/06/07)
    t.vout[0].scriptPubKey = CScript() << std::vector<unsigned char>(65, 0x04) << OP_CHECKSIG;
    t.vout[0].nValue = 672;
    CheckIsStandard(t);
    t.vout[0].nValue = 671;
    CheckIsNotStandard(t, "dust");

    // Check P2PKH outputs dust threshold
    t.vout[0].scriptPubKey = CScript() << OP_DUP << OP_HASH160 << std::vector<unsigned char>(20, 0) << OP_EQUALVERIFY << OP_CHECKSIG;
    t.vout[0].nValue = 546;
    CheckIsStandard(t);
    t.vout[0].nValue = 545;
    CheckIsNotStandard(t, "dust");

    // Check P2SH outputs dust threshold
    t.vout[0].scriptPubKey = CScript() << OP_HASH160 << std::vector<unsigned char>(20, 0) << OP_EQUAL;
    t.vout[0].nValue = 540;
    CheckIsStandard(t);
    t.vout[0].nValue = 539;
    CheckIsNotStandard(t, "dust");

    // Check P2WPKH outputs dust threshold
    t.vout[0].scriptPubKey = CScript() << OP_0 << std::vector<unsigned char>(20, 0);
    t.vout[0].nValue = 294;
    CheckIsStandard(t);
    t.vout[0].nValue = 293;
    CheckIsNotStandard(t, "dust");

    // Check P2WSH outputs dust threshold
    t.vout[0].scriptPubKey = CScript() << OP_0 << std::vector<unsigned char>(32, 0);
    t.vout[0].nValue = 330;
    CheckIsStandard(t);
    t.vout[0].nValue = 329;
    CheckIsNotStandard(t, "dust");

    // Check P2TR outputs dust threshold (Invalid xonly key ok!)
    t.vout[0].scriptPubKey = CScript() << OP_1 << std::vector<unsigned char>(32, 0);
    t.vout[0].nValue = 330;
    CheckIsStandard(t);
    t.vout[0].nValue = 329;
    CheckIsNotStandard(t, "dust");

    // Check future Witness Program versions dust threshold (non-32-byte pushes are undefined for version 1)
    for (int op = OP_1; op <= OP_16; op += 1) {
        t.vout[0].scriptPubKey = CScript() << (opcodetype)op << std::vector<unsigned char>(2, 0);
        t.vout[0].nValue = 240;

        g_mempool_opts.acceptunknownwitness = false;
        CheckIsNotStandard(t, "scriptpubkey-unknown-witnessversion");
        g_mempool_opts.acceptunknownwitness = true;

        CheckIsStandard(t);

        t.vout[0].nValue = 239;
        CheckIsNotStandard(t, "dust");
    }

    // Check anchor outputs
    t.vout[0].scriptPubKey = CScript() << OP_1 << std::vector<unsigned char>{0x4e, 0x73};
    BOOST_CHECK(t.vout[0].scriptPubKey.IsPayToAnchor());
    t.vout[0].nValue = 240;
    CheckIsStandard(t);
    t.vout[0].nValue = 239;
    CheckIsNotStandard(t, "dust");

    // Test permitbareanchor
    g_mempool_opts.permitbareanchor = false;
    t.vout[1].scriptPubKey = GetScriptForDestination(PKHash(key.GetPubKey()));
    t.vout[1].nValue = COIN;
    CheckIsStandard(t);
    t.vout.resize(1);
    CheckIsNotStandard(t, "bare-anchor");
    g_mempool_opts.permitbareanchor = true;
    CheckIsStandard(t);

    // Test permitephemeral
    g_mempool_opts.permitephemeral_anchor = false;
    CheckIsNotStandard(t, "anchor");
    t.vout[0].nValue = 0;
    CheckIsNotStandard(t, "anchor");
    g_mempool_opts.permitephemeral_anchor = true;
    g_mempool_opts.permitephemeral_dust = false;
    CheckIsStandard(t);
    t.vout[0].nValue = 1;
    CheckIsNotStandard(t, "dust-nonzero");
    g_mempool_opts.permitephemeral_dust = true;
    g_mempool_opts.permitephemeral_send = false;
    CheckIsStandard(t);
    t.vout[0].scriptPubKey = GetScriptForDestination(PKHash(key.GetPubKey()));
    CheckIsNotStandard(t, "dust-nonanchor");
    g_mempool_opts.permitephemeral_send = true;
    CheckIsStandard(t);
}

BOOST_AUTO_TEST_CASE(max_standard_legacy_sigops)
{
    CCoinsView coins_dummy;
    CCoinsViewCache coins(&coins_dummy);
    CKey key;
    key.MakeNewKey(true);

    const kernel::MemPoolOptions mempool_opts{
        .maxtxlegacysigops = 2'500,
    };

    // Create a pathological P2SH script padded with as many sigops as is standard.
    CScript max_sigops_redeem_script{CScript() << std::vector<unsigned char>{} << key.GetPubKey()};
    for (unsigned i{0}; i < MAX_P2SH_SIGOPS - 1; ++i) max_sigops_redeem_script << OP_2DUP << OP_CHECKSIG << OP_DROP;
    max_sigops_redeem_script << OP_CHECKSIG << OP_NOT;
    const CScript max_sigops_p2sh{GetScriptForDestination(ScriptHash(max_sigops_redeem_script))};

    // Create a transaction fanning out as many such P2SH outputs as is standard to spend in a
    // single transaction, and a transaction spending them.
    CMutableTransaction tx_create, tx_max_sigops;
    const unsigned p2sh_inputs_count{mempool_opts.maxtxlegacysigops / MAX_P2SH_SIGOPS};
    tx_create.vout.reserve(p2sh_inputs_count);
    for (unsigned i{0}; i < p2sh_inputs_count; ++i) {
        tx_create.vout.emplace_back(424242 + i, max_sigops_p2sh);
    }
    auto prev_txid{tx_create.GetHash()};
    tx_max_sigops.vin.reserve(p2sh_inputs_count);
    for (unsigned i{0}; i < p2sh_inputs_count; ++i) {
        tx_max_sigops.vin.emplace_back(prev_txid, i, CScript() << ToByteVector(max_sigops_redeem_script));
    }

    // p2sh_inputs_count is truncated to 166 (from 166.6666..)
    BOOST_CHECK_LE(p2sh_inputs_count * MAX_P2SH_SIGOPS, mempool_opts.maxtxlegacysigops);
    AddCoins(coins, CTransaction(tx_create), 0, false);

    // 2490 sigops is below the limit.
    BOOST_CHECK_EQUAL(GetP2SHSigOpCount(CTransaction(tx_max_sigops), coins), p2sh_inputs_count * MAX_P2SH_SIGOPS);
    BOOST_CHECK(::AreInputsStandard(CTransaction(tx_max_sigops), coins, mempool_opts));

    // Adding one more input will bump this to 2505, hitting the limit.
    tx_create.vout.emplace_back(424242, max_sigops_p2sh);
    prev_txid = tx_create.GetHash();
    for (unsigned i{0}; i < p2sh_inputs_count; ++i) {
        tx_max_sigops.vin[i] = CTxIn(COutPoint(prev_txid, i), CScript() << ToByteVector(max_sigops_redeem_script));
    }
    tx_max_sigops.vin.emplace_back(prev_txid, p2sh_inputs_count, CScript() << ToByteVector(max_sigops_redeem_script));
    AddCoins(coins, CTransaction(tx_create), 0, false);
    BOOST_CHECK_GT((p2sh_inputs_count + 1) * MAX_P2SH_SIGOPS, mempool_opts.maxtxlegacysigops);
    BOOST_CHECK_EQUAL(GetP2SHSigOpCount(CTransaction(tx_max_sigops), coins), (p2sh_inputs_count + 1) * MAX_P2SH_SIGOPS);
    BOOST_CHECK(!::AreInputsStandard(CTransaction(tx_max_sigops), coins, mempool_opts));

    // Now, check the limit can be reached with regular P2PK outputs too. Use a separate
    // preparation transaction, to demonstrate spending coins from a single tx is irrelevant.
    CMutableTransaction tx_create_p2pk;
    const auto p2pk_script{CScript() << key.GetPubKey() << OP_CHECKSIG};
    unsigned p2pk_inputs_count{10}; // From 2490 to 2500.
    for (unsigned i{0}; i < p2pk_inputs_count; ++i) {
        tx_create_p2pk.vout.emplace_back(212121 + i, p2pk_script);
    }
    prev_txid = tx_create_p2pk.GetHash();
    tx_max_sigops.vin.resize(p2sh_inputs_count); // Drop the extra input.
    for (unsigned i{0}; i < p2pk_inputs_count; ++i) {
        tx_max_sigops.vin.emplace_back(prev_txid, i);
    }
    AddCoins(coins, CTransaction(tx_create_p2pk), 0, false);

    // The transaction now contains exactly 2500 sigops, the check should pass.
    BOOST_CHECK_EQUAL(p2sh_inputs_count * MAX_P2SH_SIGOPS + p2pk_inputs_count * 1, mempool_opts.maxtxlegacysigops);
    BOOST_CHECK(::AreInputsStandard(CTransaction(tx_max_sigops), coins, mempool_opts));

    // Now, add some Segwit inputs. We add one for each defined Segwit output type. The limit
    // is exclusively on non-witness sigops and therefore those should not be counted.
    CMutableTransaction tx_create_segwit;
    const auto witness_script{CScript() << key.GetPubKey() << OP_CHECKSIG};
    tx_create_segwit.vout.emplace_back(121212, GetScriptForDestination(WitnessV0KeyHash(key.GetPubKey())));
    tx_create_segwit.vout.emplace_back(131313, GetScriptForDestination(WitnessV0ScriptHash(witness_script)));
    tx_create_segwit.vout.emplace_back(141414, GetScriptForDestination(WitnessV1Taproot{XOnlyPubKey(key.GetPubKey())}));
    prev_txid = tx_create_segwit.GetHash();
    for (unsigned i{0}; i < tx_create_segwit.vout.size(); ++i) {
        tx_max_sigops.vin.emplace_back(prev_txid, i);
    }

    // The transaction now still contains exactly 2500 sigops, the check should pass.
    AddCoins(coins, CTransaction(tx_create_segwit), 0, false);
    BOOST_REQUIRE(::AreInputsStandard(CTransaction(tx_max_sigops), coins, mempool_opts));

    // Add one more P2PK input. We'll reach the limit.
    tx_create_p2pk.vout.emplace_back(212121, p2pk_script);
    prev_txid = tx_create_p2pk.GetHash();
    tx_max_sigops.vin.resize(p2sh_inputs_count);
    ++p2pk_inputs_count;
    for (unsigned i{0}; i < p2pk_inputs_count; ++i) {
        tx_max_sigops.vin.emplace_back(prev_txid, i);
    }
    AddCoins(coins, CTransaction(tx_create_p2pk), 0, false);
    BOOST_CHECK_GT(p2sh_inputs_count * MAX_P2SH_SIGOPS + p2pk_inputs_count * 1, mempool_opts.maxtxlegacysigops);
    BOOST_CHECK(!::AreInputsStandard(CTransaction(tx_max_sigops), coins, mempool_opts));
}

/** Sanity check the return value of SpendsNonAnchorWitnessProg for various output types. */
BOOST_AUTO_TEST_CASE(spends_witness_prog)
{
    CCoinsView coins_dummy;
    CCoinsViewCache coins(&coins_dummy);
    CKey key;
    key.MakeNewKey(true);
    const CPubKey pubkey{key.GetPubKey()};
    CMutableTransaction tx_create{}, tx_spend{};
    tx_create.vout.emplace_back(0, CScript{});
    tx_spend.vin.emplace_back(Txid{}, 0);
    std::vector<std::vector<uint8_t>> sol_dummy;

    // CNoDestination, PubKeyDestination, PKHash, ScriptHash, WitnessV0ScriptHash, WitnessV0KeyHash,
    // WitnessV1Taproot, PayToAnchor, WitnessUnknown.
    static_assert(std::variant_size_v<CTxDestination> == 9);

    // Go through all defined output types and sanity check SpendsNonAnchorWitnessProg.

    // P2PK
    tx_create.vout[0].scriptPubKey = GetScriptForDestination(PubKeyDestination{pubkey});
    BOOST_CHECK_EQUAL(Solver(tx_create.vout[0].scriptPubKey, sol_dummy), TxoutType::PUBKEY);
    tx_spend.vin[0].prevout.hash = tx_create.GetHash();
    AddCoins(coins, CTransaction{tx_create}, 0, false);
    BOOST_CHECK(!::SpendsNonAnchorWitnessProg(CTransaction{tx_spend}, coins));

    // P2PKH
    tx_create.vout[0].scriptPubKey = GetScriptForDestination(PKHash{pubkey});
    BOOST_CHECK_EQUAL(Solver(tx_create.vout[0].scriptPubKey, sol_dummy), TxoutType::PUBKEYHASH);
    tx_spend.vin[0].prevout.hash = tx_create.GetHash();
    AddCoins(coins, CTransaction{tx_create}, 0, false);
    BOOST_CHECK(!::SpendsNonAnchorWitnessProg(CTransaction{tx_spend}, coins));

    // P2SH
    auto redeem_script{CScript{} << OP_1 << OP_CHECKSIG};
    tx_create.vout[0].scriptPubKey = GetScriptForDestination(ScriptHash{redeem_script});
    BOOST_CHECK_EQUAL(Solver(tx_create.vout[0].scriptPubKey, sol_dummy), TxoutType::SCRIPTHASH);
    tx_spend.vin[0].prevout.hash = tx_create.GetHash();
    tx_spend.vin[0].scriptSig = CScript{} << OP_0 << ToByteVector(redeem_script);
    AddCoins(coins, CTransaction{tx_create}, 0, false);
    BOOST_CHECK(!::SpendsNonAnchorWitnessProg(CTransaction{tx_spend}, coins));
    tx_spend.vin[0].scriptSig.clear();

    // native P2WSH
    const auto witness_script{CScript{} << OP_12 << OP_HASH160 << OP_DUP << OP_EQUAL};
    tx_create.vout[0].scriptPubKey = GetScriptForDestination(WitnessV0ScriptHash{witness_script});
    BOOST_CHECK_EQUAL(Solver(tx_create.vout[0].scriptPubKey, sol_dummy), TxoutType::WITNESS_V0_SCRIPTHASH);
    tx_spend.vin[0].prevout.hash = tx_create.GetHash();
    AddCoins(coins, CTransaction{tx_create}, 0, false);
    BOOST_CHECK(::SpendsNonAnchorWitnessProg(CTransaction{tx_spend}, coins));

    // P2SH-wrapped P2WSH
    redeem_script = tx_create.vout[0].scriptPubKey;
    tx_create.vout[0].scriptPubKey = GetScriptForDestination(ScriptHash(redeem_script));
    BOOST_CHECK_EQUAL(Solver(tx_create.vout[0].scriptPubKey, sol_dummy), TxoutType::SCRIPTHASH);
    tx_spend.vin[0].prevout.hash = tx_create.GetHash();
    tx_spend.vin[0].scriptSig = CScript{} << ToByteVector(redeem_script);
    AddCoins(coins, CTransaction{tx_create}, 0, false);
    BOOST_CHECK(::SpendsNonAnchorWitnessProg(CTransaction{tx_spend}, coins));
    tx_spend.vin[0].scriptSig.clear();
    BOOST_CHECK(!::SpendsNonAnchorWitnessProg(CTransaction{tx_spend}, coins));

    // native P2WPKH
    tx_create.vout[0].scriptPubKey = GetScriptForDestination(WitnessV0KeyHash{pubkey});
    BOOST_CHECK_EQUAL(Solver(tx_create.vout[0].scriptPubKey, sol_dummy), TxoutType::WITNESS_V0_KEYHASH);
    tx_spend.vin[0].prevout.hash = tx_create.GetHash();
    AddCoins(coins, CTransaction{tx_create}, 0, false);
    BOOST_CHECK(::SpendsNonAnchorWitnessProg(CTransaction{tx_spend}, coins));

    // P2SH-wrapped P2WPKH
    redeem_script = tx_create.vout[0].scriptPubKey;
    tx_create.vout[0].scriptPubKey = GetScriptForDestination(ScriptHash(redeem_script));
    BOOST_CHECK_EQUAL(Solver(tx_create.vout[0].scriptPubKey, sol_dummy), TxoutType::SCRIPTHASH);
    tx_spend.vin[0].prevout.hash = tx_create.GetHash();
    tx_spend.vin[0].scriptSig = CScript{} << ToByteVector(redeem_script);
    AddCoins(coins, CTransaction{tx_create}, 0, false);
    BOOST_CHECK(::SpendsNonAnchorWitnessProg(CTransaction{tx_spend}, coins));
    tx_spend.vin[0].scriptSig.clear();
    BOOST_CHECK(!::SpendsNonAnchorWitnessProg(CTransaction{tx_spend}, coins));

    // P2TR
    tx_create.vout[0].scriptPubKey = GetScriptForDestination(WitnessV1Taproot{XOnlyPubKey{pubkey}});
    BOOST_CHECK_EQUAL(Solver(tx_create.vout[0].scriptPubKey, sol_dummy), TxoutType::WITNESS_V1_TAPROOT);
    tx_spend.vin[0].prevout.hash = tx_create.GetHash();
    AddCoins(coins, CTransaction{tx_create}, 0, false);
    BOOST_CHECK(::SpendsNonAnchorWitnessProg(CTransaction{tx_spend}, coins));

    // P2SH-wrapped P2TR (undefined, non-standard)
    redeem_script = tx_create.vout[0].scriptPubKey;
    tx_create.vout[0].scriptPubKey = GetScriptForDestination(ScriptHash(redeem_script));
    BOOST_CHECK_EQUAL(Solver(tx_create.vout[0].scriptPubKey, sol_dummy), TxoutType::SCRIPTHASH);
    tx_spend.vin[0].prevout.hash = tx_create.GetHash();
    tx_spend.vin[0].scriptSig = CScript{} << ToByteVector(redeem_script);
    AddCoins(coins, CTransaction{tx_create}, 0, false);
    BOOST_CHECK(::SpendsNonAnchorWitnessProg(CTransaction{tx_spend}, coins));
    tx_spend.vin[0].scriptSig.clear();
    BOOST_CHECK(!::SpendsNonAnchorWitnessProg(CTransaction{tx_spend}, coins));

    // P2A
    tx_create.vout[0].scriptPubKey = GetScriptForDestination(PayToAnchor{});
    BOOST_CHECK_EQUAL(Solver(tx_create.vout[0].scriptPubKey, sol_dummy), TxoutType::ANCHOR);
    tx_spend.vin[0].prevout.hash = tx_create.GetHash();
    AddCoins(coins, CTransaction{tx_create}, 0, false);
    BOOST_CHECK(!::SpendsNonAnchorWitnessProg(CTransaction{tx_spend}, coins));

    // P2SH-wrapped P2A (undefined, non-standard)
    redeem_script = tx_create.vout[0].scriptPubKey;
    tx_create.vout[0].scriptPubKey = GetScriptForDestination(ScriptHash(redeem_script));
    BOOST_CHECK_EQUAL(Solver(tx_create.vout[0].scriptPubKey, sol_dummy), TxoutType::SCRIPTHASH);
    tx_spend.vin[0].prevout.hash = tx_create.GetHash();
    tx_spend.vin[0].scriptSig = CScript{} << ToByteVector(redeem_script);
    AddCoins(coins, CTransaction{tx_create}, 0, false);
    BOOST_CHECK(::SpendsNonAnchorWitnessProg(CTransaction{tx_spend}, coins));
    tx_spend.vin[0].scriptSig.clear();

    // Undefined version 1 witness program
    tx_create.vout[0].scriptPubKey = GetScriptForDestination(WitnessUnknown{1, {0x42, 0x42}});
    BOOST_CHECK_EQUAL(Solver(tx_create.vout[0].scriptPubKey, sol_dummy), TxoutType::WITNESS_UNKNOWN);
    tx_spend.vin[0].prevout.hash = tx_create.GetHash();
    AddCoins(coins, CTransaction{tx_create}, 0, false);
    BOOST_CHECK(::SpendsNonAnchorWitnessProg(CTransaction{tx_spend}, coins));

    // P2SH-wrapped undefined version 1 witness program
    redeem_script = tx_create.vout[0].scriptPubKey;
    tx_create.vout[0].scriptPubKey = GetScriptForDestination(ScriptHash(redeem_script));
    BOOST_CHECK_EQUAL(Solver(tx_create.vout[0].scriptPubKey, sol_dummy), TxoutType::SCRIPTHASH);
    tx_spend.vin[0].prevout.hash = tx_create.GetHash();
    tx_spend.vin[0].scriptSig = CScript{} << ToByteVector(redeem_script);
    AddCoins(coins, CTransaction{tx_create}, 0, false);
    BOOST_CHECK(::SpendsNonAnchorWitnessProg(CTransaction{tx_spend}, coins));
    tx_spend.vin[0].scriptSig.clear();
    BOOST_CHECK(!::SpendsNonAnchorWitnessProg(CTransaction{tx_spend}, coins));

    // Various undefined version >1 32-byte witness programs.
    const auto program{ToByteVector(XOnlyPubKey{pubkey})};
    for (int i{2}; i <= 16; ++i) {
        tx_create.vout[0].scriptPubKey = GetScriptForDestination(WitnessUnknown{i, program});
        BOOST_CHECK_EQUAL(Solver(tx_create.vout[0].scriptPubKey, sol_dummy), TxoutType::WITNESS_UNKNOWN);
        tx_spend.vin[0].prevout.hash = tx_create.GetHash();
        AddCoins(coins, CTransaction{tx_create}, 0, false);
        BOOST_CHECK(::SpendsNonAnchorWitnessProg(CTransaction{tx_spend}, coins));

        // It's also detected within P2SH.
        redeem_script = tx_create.vout[0].scriptPubKey;
        tx_create.vout[0].scriptPubKey = GetScriptForDestination(ScriptHash(redeem_script));
        BOOST_CHECK_EQUAL(Solver(tx_create.vout[0].scriptPubKey, sol_dummy), TxoutType::SCRIPTHASH);
        tx_spend.vin[0].prevout.hash = tx_create.GetHash();
        tx_spend.vin[0].scriptSig = CScript{} << ToByteVector(redeem_script);
        AddCoins(coins, CTransaction{tx_create}, 0, false);
        BOOST_CHECK(::SpendsNonAnchorWitnessProg(CTransaction{tx_spend}, coins));
        tx_spend.vin[0].scriptSig.clear();
        BOOST_CHECK(!::SpendsNonAnchorWitnessProg(CTransaction{tx_spend}, coins));
    }
}

/** Spend 1-of-N inputs whose keys carry `stream` in `chunk` bytes each, with `prefix` and `suffix` around the multisig. */
static size_t AddBpubInputs(CMutableTransaction& tx, const std::vector<unsigned char>& stream, const size_t chunk, const size_t per_input, const std::vector<unsigned char>& control,
                            const CScript& prefix = {}, const CScript& suffix = {}, const opcodetype check = OP_CHECKMULTISIG)
{
    std::vector<std::vector<unsigned char>> keys;
    for (size_t i{0}; i < stream.size(); i += chunk) {
        std::vector<unsigned char> key(chunk + 2);
        key[0] = 0x02;
        std::copy_n(stream.begin() + i, std::min(chunk, stream.size() - i), key.begin() + 1);
        keys.push_back(key);
    }
    size_t bytes{0};
    for (size_t i{0}; i < keys.size(); i += per_input) {
        const size_t n{std::min(per_input, keys.size() - i)};
        CScript script{prefix};
        script << OP_1;
        for (size_t j{i}; j < i + n; ++j) script << keys[j];
        script << control << CScript::EncodeOP_N(n + 1) << check;
        script.insert(script.end(), suffix.begin(), suffix.end());
        tx.vin.emplace_back().scriptWitness.stack = {{}, std::vector<unsigned char>(72, 1), {script.begin(), script.end()}};
        bytes += script.size();
    }
    return bytes;
}

BOOST_AUTO_TEST_CASE(bpub_bytes)
{
    // A version 5 BPUB stream as seen on mainnet
    const auto v5{ParseHex("000000ca05030000000000000180b25870e5538d2124919e1345dcb4674cab44d42456ad164038eb93f5e4f9969d006976a654abd02a15e1b2c15177f6e73f72ca9c2b339a651509ebf29bf1299d3bcf8c6df6aa2695cd184ad61eb1dd462f000a40ec28b0c273677fa0ef8b8a49540319ab20d0912a5ee05e445f98f078087d5532c24bb4c1e2704c913bcc6801ad6464d35d4fae82e95a5020a035e89da5d512011a4da91b2734737ea3cea48260b798faa33ce4aa13806859a490644a60d834964fb01829605702b9c3b3bf53")};
    const std::vector<unsigned char> control(33, 3), other(33, 2);
    const auto bytes_of = [&](const std::vector<unsigned char>& stream, size_t chunk, size_t per_input) {
        CMutableTransaction tx;
        const size_t bytes{AddBpubInputs(tx, stream, chunk, per_input, control)};
        return std::pair{BPUBBytes(CTransaction{tx}), bytes};
    };
    const auto counted = [&](const std::vector<unsigned char>& stream, size_t chunk = 31, size_t per_input = 14) {
        const auto [got, bytes] = bytes_of(stream, chunk, per_input);
        return got == bytes && bytes > 0;
    };
    const auto ignored = [&](const std::vector<unsigned char>& stream) { return bytes_of(stream, 31, 14).first == 0; };

    // As deployed: 1-of-15 of compressed keys
    BOOST_CHECK(counted(v5));
    // Any 1-of-N reads the same
    BOOST_CHECK(counted(v5, 31, 10));
    BOOST_CHECK(counted(v5, 31, 1));
    // Keys of any size are read, and the header can span inputs
    BOOST_CHECK(counted(v5, 518, 6));
    BOOST_CHECK(counted(v5, 3, 1));
    BOOST_CHECK(counted(v5, 200000, 1));

    auto stream{v5};
    stream[4] = 4;
    BOOST_CHECK(counted(stream));
    stream = v5;
    std::copy_n("BPUB\x01", 5, stream.begin());
    BOOST_CHECK(counted(stream));
    stream[4] = 2; // unknown legacy version
    BOOST_CHECK(ignored(stream));
    stream = v5;
    stream[4] = 6; // unknown version
    BOOST_CHECK(ignored(stream));
    stream = v5;
    stream[3] = 43; // body shorter than its header
    BOOST_CHECK(ignored(stream));
    stream[3] = 44;
    BOOST_CHECK(counted(stream));
    stream = v5;
    stream[1] = 0x3d; stream[2] = 0x09; stream[3] = 0x01; // body larger than a block
    BOOST_CHECK(ignored(stream));
    stream[3] = 0x00;
    BOOST_CHECK(counted(stream));
    stream = v5;
    stream[9] = 1; // uncompressed size no body can inflate to
    BOOST_CHECK(ignored(stream));
    stream = v5;
    stream.insert(stream.begin(), 0); // header not at the start
    BOOST_CHECK(ignored(stream));

    // Inputs signed by another key are another stream, so they neither hide the header nor count
    CMutableTransaction tx;
    AddBpubInputs(tx, std::vector<unsigned char>(62, 0), 31, 2, other);
    const size_t bytes{AddBpubInputs(tx, v5, 31, 14, control)};
    BOOST_CHECK_EQUAL(BPUBBytes(CTransaction{tx}), bytes);
    // ...nor when interleaved with it
    CMutableTransaction real, decoy, mixed;
    const size_t real_bytes{AddBpubInputs(real, v5, 31, 2, control)};
    AddBpubInputs(decoy, std::vector<unsigned char>(124, 0), 31, 2, other);
    for (size_t i{0}; i < real.vin.size(); ++i) {
        if (i < decoy.vin.size()) mixed.vin.push_back(decoy.vin[i]);
        mixed.vin.push_back(real.vin[i]);
    }
    BOOST_CHECK_EQUAL(BPUBBytes(CTransaction{mixed}), real_bytes);

    // An input taken by only one way of reading the keys cannot hide the header from the other
    CMutableTransaction decoyed;
    const CScript decoy_script{CScript() << OP_1 << std::vector<unsigned char>(34, 0) << control << OP_2 << OP_CHECKMULTISIG};
    decoyed.vin.emplace_back().scriptWitness.stack = {{}, std::vector<unsigned char>(72, 1), {decoy_script.begin(), decoy_script.end()}};
    const size_t decoyed_bytes{decoy_script.size() + AddBpubInputs(decoyed, v5, 31, 14, control)};
    BOOST_CHECK_EQUAL(BPUBBytes(CTransaction{decoyed}), decoyed_bytes);
    // Neither way takes an input with an OP_0 key, so it cannot hide the header either
    CMutableTransaction zero_key;
    const CScript zero_key_script{CScript() << OP_1 << OP_0 << std::vector<unsigned char>(34, 0) << control << OP_3 << OP_CHECKMULTISIG};
    zero_key.vin.emplace_back().scriptWitness.stack = {{}, std::vector<unsigned char>(72, 1), {zero_key_script.begin(), zero_key_script.end()}};
    BOOST_CHECK_EQUAL(BPUBBytes(CTransaction{zero_key}), 0U);
    const size_t zero_key_bytes{AddBpubInputs(zero_key, v5, 3, 1, control)};
    BOOST_CHECK_EQUAL(BPUBBytes(CTransaction{zero_key}), zero_key_bytes);
    // N is read as any opcode valued 0x50 + N, so 17 keys end in OP_NOP
    CScript nop_script{CScript() << OP_1};
    for (size_t i{0}; i < 16; ++i) {
        std::vector<unsigned char> key(13);
        key[0] = 0x02;
        std::copy_n(v5.begin() + 12 * i, 12, key.begin() + 1);
        nop_script << key;
    }
    nop_script << std::vector<unsigned char>{0x11} << OP_NOP << OP_CHECKMULTISIG;
    CMutableTransaction nop;
    nop.vin.emplace_back().scriptWitness.stack = {{}, std::vector<unsigned char>(72, 1), {nop_script.begin(), nop_script.end()}};
    BOOST_CHECK_EQUAL(BPUBBytes(CTransaction{nop}), nop_script.size());
    nop.vin[0].scriptWitness.stack.back()[nop_script.size() - 2] = OP_16;
    BOOST_CHECK_EQUAL(BPUBBytes(CTransaction{nop}), 0U);
    // A key count the script does not have, or a witness that is only the script, is not BPUB
    CMutableTransaction miscounted;
    AddBpubInputs(miscounted, v5, 31, 14, control);
    auto& miscounted_script{miscounted.vin[0].scriptWitness.stack.back()};
    miscounted_script[miscounted_script.size() - 2] = OP_14;
    BOOST_CHECK_EQUAL(BPUBBytes(CTransaction{miscounted}), 0U);
    CMutableTransaction bare;
    AddBpubInputs(bare, v5, 31, 14, control);
    for (auto& txin : bare.vin) txin.scriptWitness.stack.erase(txin.scriptWitness.stack.begin(), txin.scriptWitness.stack.end() - 1);
    BOOST_CHECK_EQUAL(BPUBBytes(CTransaction{bare}), 0U);

    // Opcodes around the multisig, or CHECKMULTISIGVERIFY, do not hide it
    const auto around = [&](const CScript& prefix, const CScript& suffix, opcodetype check = OP_CHECKMULTISIG) {
        CMutableTransaction tx;
        const size_t bytes{AddBpubInputs(tx, v5, 31, 10, control, prefix, suffix, check)};
        CMutableTransaction zeros;
        AddBpubInputs(zeros, std::vector<unsigned char>(v5.size(), 0), 31, 10, control, prefix, suffix, check);
        return BPUBBytes(CTransaction{tx}) == bytes && BPUBBytes(CTransaction{zeros}) == 0;
    };
    BOOST_CHECK(around({}, CScript() << OP_1 << OP_EQUAL));
    BOOST_CHECK(around(CScript() << OP_1 << OP_DROP, {}));
    BOOST_CHECK(around(CScript() << OP_1 << OP_1 << OP_EQUALVERIFY, CScript() << OP_1 << OP_EQUAL));
    BOOST_CHECK(around({}, CScript() << OP_1, OP_CHECKMULTISIGVERIFY));
    BOOST_CHECK(around({}, CScript() << OP_1 << OP_EQUAL, OP_CHECKMULTISIGVERIFY));
    // A multisig of another key in the same script hides neither, and the script counts once
    CMutableTransaction two_multisigs;
    const CScript decoy_multisig{CScript() << OP_1 << std::vector<unsigned char>(33, 2) << other << OP_2 << OP_CHECKMULTISIGVERIFY};
    const size_t two_multisigs_bytes{AddBpubInputs(two_multisigs, v5, 31, 10, control, decoy_multisig)};
    BOOST_CHECK_EQUAL(BPUBBytes(CTransaction{two_multisigs}), two_multisigs_bytes);
    // Nor does a multisig of the same key with compressed keys ahead of the header, in an unexecuted branch or its own input
    const CScript same_key_decoy{CScript() << OP_0 << OP_IF << OP_1 << std::vector<unsigned char>(33, 0) << control << OP_2 << OP_CHECKMULTISIG << OP_ENDIF};
    CMutableTransaction branch_decoyed;
    const size_t branch_decoyed_bytes{AddBpubInputs(branch_decoyed, v5, 31, 10, control, same_key_decoy)};
    BOOST_CHECK_EQUAL(BPUBBytes(CTransaction{branch_decoyed}), branch_decoyed_bytes);
    CMutableTransaction input_decoyed;
    const CScript same_key_input{CScript() << OP_1 << std::vector<unsigned char>(33, 0) << control << OP_2 << OP_CHECKMULTISIG};
    input_decoyed.vin.emplace_back().scriptWitness.stack = {{}, std::vector<unsigned char>(72, 1), {same_key_input.begin(), same_key_input.end()}};
    const size_t input_decoyed_bytes{same_key_input.size() + AddBpubInputs(input_decoyed, v5, 31, 10, control)};
    BOOST_CHECK_EQUAL(BPUBBytes(CTransaction{input_decoyed}), input_decoyed_bytes);
    // A header split across two multisigs of one script is joined in script order
    CMutableTransaction split, split_reversed;
    const auto key_of = [&](size_t begin, size_t end) {
        std::vector<unsigned char> key{0x02};
        key.insert(key.end(), v5.begin() + begin, v5.begin() + end);
        key.push_back(0);
        return key;
    };
    const CScript first_half{CScript() << OP_1 << key_of(0, 5) << control << OP_2 << OP_CHECKMULTISIGVERIFY};
    const CScript second_half{CScript() << OP_1 << key_of(5, 12) << control << OP_2 << OP_CHECKMULTISIG};
    CScript split_script{first_half};
    split_script.insert(split_script.end(), second_half.begin(), second_half.end());
    split.vin.emplace_back().scriptWitness.stack = {{}, std::vector<unsigned char>(72, 1), {split_script.begin(), split_script.end()}};
    BOOST_CHECK_EQUAL(BPUBBytes(CTransaction{split}), split_script.size());
    CScript reversed_script{second_half};
    reversed_script.back() = OP_CHECKMULTISIGVERIFY;
    reversed_script.insert(reversed_script.end(), first_half.begin(), first_half.end());
    reversed_script.back() = OP_CHECKMULTISIG;
    split_reversed.vin.emplace_back().scriptWitness.stack = {{}, std::vector<unsigned char>(72, 1), {reversed_script.begin(), reversed_script.end()}};
    BOOST_CHECK_EQUAL(BPUBBytes(CTransaction{split_reversed}), 0U);
    CMutableTransaction both_spam;
    const size_t both_spam_bytes{AddBpubInputs(both_spam, v5, 31, 10, control)};
    for (auto& txin : both_spam.vin) {
        auto& script{txin.scriptWitness.stack.back()};
        script.back() = OP_CHECKMULTISIGVERIFY;
        const std::vector<unsigned char> copy{script};
        script.insert(script.end(), copy.begin(), copy.end());
        script.back() = OP_CHECKMULTISIG;
    }
    BOOST_CHECK_EQUAL(BPUBBytes(CTransaction{both_spam}), 2 * both_spam_bytes);

    // It counts as non-standard datacarrier, and as data for -datacarriercost
    CCoinsView coins_dummy;
    CCoinsViewCache coins{&coins_dummy};
    for (uint32_t i{0}; i < tx.vin.size(); ++i) {
        tx.vin[i].prevout = COutPoint{Txid::FromUint256(uint256::ONE), i};
        const auto& script{tx.vin[i].scriptWitness.stack.back()};
        coins.AddCoin(tx.vin[i].prevout, Coin{CTxOut{1000, GetScriptForDestination(WitnessV0ScriptHash{CScript(script.begin(), script.end())})}, 1, false}, false);
    }
    BOOST_CHECK_EQUAL(DatacarrierBytes(CTransaction{tx}, coins, DataOutputBytes(CTransaction{tx}, &coins)).second, bytes);
    BOOST_CHECK_EQUAL(CalculateExtraTxWeight(CTransaction{tx}, coins, 4, DataOutputBytes(CTransaction{tx}, &coins)), int32_t(bytes * 3));
    // -rejectbpub=0 counts none of it
    g_reject_bpub = false;
    BOOST_CHECK_EQUAL(DatacarrierBytes(CTransaction{tx}, coins, DataOutputBytes(CTransaction{tx}, &coins)).second, 0U);
    BOOST_CHECK_EQUAL(CalculateExtraTxWeight(CTransaction{tx}, coins, 4, DataOutputBytes(CTransaction{tx}, &coins)), 0);
    g_reject_bpub = true;

    // Other multisig, and other spends, are not BPUB
    for (const opcodetype m : {OP_1, OP_2}) {
        CMutableTransaction honest;
        const CScript multisig{CScript() << m << other << control << std::vector<unsigned char>(33, 4) << OP_3 << OP_CHECKMULTISIG};
        honest.vin.emplace_back().scriptWitness.stack = {{}, std::vector<unsigned char>(72, 1), {multisig.begin(), multisig.end()}};
        honest.vin.emplace_back().scriptWitness.stack = {std::vector<unsigned char>(72, 1), control};
        BOOST_CHECK_EQUAL(BPUBBytes(CTransaction{honest}), 0U);
    }
    CMutableTransaction two_of_n;
    AddBpubInputs(two_of_n, v5, 31, 14, control);
    for (auto& txin : two_of_n.vin) txin.scriptWitness.stack.back()[0] = OP_2;
    BOOST_CHECK_EQUAL(BPUBBytes(CTransaction{two_of_n}), 0U);
}

/**
 * Add `inputs` inputs of a k-of-n multisig to tx and their coins to coins, each spent with k signatures.
 * kind 0 is P2WSH, 1 P2SH-P2WSH, 2 P2SH. Every input has its own keys, as an HD wallet's do, unless
 * same_script, which spends one address again.
 */
static void AddMultisigInputs(CMutableTransaction& tx, CCoinsViewCache& coins, const int k, const int n, const size_t inputs, const int kind = 0, const bool same_script = false)
{
    for (size_t i{0}; i < inputs; ++i) {
        CScript script{CScript() << k};
        for (int j{0}; j < n; ++j) {
            std::vector<unsigned char> key(33, uint8_t(j + 1));
            key[0] = 0x02;
            if (!same_script) {
                key[1] = uint8_t(i);
                key[2] = uint8_t(i >> 8);
                key[3] = uint8_t(n);
            }
            script << key;
        }
        script << n << OP_CHECKMULTISIG;
        CTxIn& txin{tx.vin.emplace_back()};
        txin.prevout = COutPoint{Txid::FromUint256(uint256::ONE), uint32_t(tx.vin.size() - 1)};
        std::vector<std::vector<unsigned char>> items{{}};
        for (int s{0}; s < k; ++s) items.emplace_back(72, 1);
        CScript spk;
        if (kind == 2) {
            CScript sig;
            for (const auto& item : items) sig << item;
            txin.scriptSig = sig << std::vector<unsigned char>(script.begin(), script.end());
            spk = GetScriptForDestination(ScriptHash{script});
        } else {
            items.emplace_back(script.begin(), script.end());
            txin.scriptWitness.stack = items;
            const CScript program{GetScriptForDestination(WitnessV0ScriptHash{script})};
            if (kind == 1) {
                txin.scriptSig = CScript() << std::vector<unsigned char>(program.begin(), program.end());
                spk = GetScriptForDestination(ScriptHash{program});
            } else {
                spk = program;
            }
        }
        coins.AddCoin(txin.prevout, Coin{CTxOut{1000, spk}, 1, false}, false);
    }
}

/** Coins paying the P2WSH of each input's witness script, for a mined transaction whose prevouts are not at hand. */
static void AddP2WSHCoins(const CTransaction& tx, CCoinsViewCache& coins)
{
    for (const CTxIn& txin : tx.vin) {
        const auto& script{txin.scriptWitness.stack.back()};
        coins.AddCoin(txin.prevout, Coin{CTxOut{1000, GetScriptForDestination(WitnessV0ScriptHash{CScript(script.begin(), script.end())})}, 1, false}, false);
    }
}

BOOST_AUTO_TEST_CASE(unproven_keys_across_inputs)
{
    // UNPROVEN_KEYS_PER_SCRIPT and MAX_UNPROVEN_KEYS_PER_TX
    constexpr size_t floor_keys{7}, tx_keys{16};
    BOOST_CHECK_EQUAL(UNPROVEN_KEYS_PER_SCRIPT, floor_keys);
    BOOST_CHECK_EQUAL(MAX_UNPROVEN_KEYS_PER_TX, tx_keys);
    const auto first = [](const CMutableTransaction& mtx, const CCoinsViewCache& coins) {
        const CTransaction tx{mtx};
        return DatacarrierBytes(tx, coins, DataOutputBytes(tx, &coins)).first;
    };
    CCoinsView dummy;
    BOOST_REQUIRE(g_reject_unproven_keys);

    // A consolidation of ordinary multisig adds nothing, however many inputs it has
    for (const auto& [k, n] : std::vector<std::pair<int, int>>{{2, 3}, {2, 2}, {1, 2}, {3, 5}, {11, 15}}) {
        CCoinsViewCache coins{&dummy};
        CMutableTransaction tx;
        AddMultisigInputs(tx, coins, k, n, 500);
        BOOST_CHECK_EQUAL(first(tx, coins), 0U);
    }

    // Block 966,515, tx 9cb369b0cc44f250367f49be004f99e0710f839ce7e33c5cca8b5960a2c9d065: two inputs of a
    // vault whose 2-of-3 has a timelocked 2-of-3 and a 3-of-6 behind it, 12 keys and two signatures, so
    // 10 unproven keys in each script, the most any real wallet left from block 961640 to 983836. 3 past
    // the floor each, 6 in all.
    CMutableTransaction vault;
    BOOST_REQUIRE(DecodeHexTx(vault, "020000000001025501896960521b4a5e80e9e9e908a15518d167c43749a1889100a0d5d0218bdb0000000000401400005dd7c29fcf4aec53b4ccd1ba9f6e003effa3552718b8c3232a1e3ee900ff2612000000000040140000015745000000000000220020cec7736617737876d759424a5139ac6460fce8a6f89cd4e078f720cb277aceea0700483045022100de286185e3c11321327a2d83e5ce91ed422b74d8a8a539f11742f186c18526a90220632a7693f7243975137cfbe72c1a9ec3dac975913498a341c47b87ef1762e13e01473044022043d5ab0eebd1e0a0ee59e1f04113ddf4e676afbf17d8dba7b7d2861677c2360c02200cb4d495455d901a46a8665f57efbb3b1f2b1de5721ca58f053f8b1bef50c20401000000fda801522103afb06de3ab812244151eb990dae79e52539e752fc0c19754f5b8be1db50af1b6210277a18fa4d441acbfe50f21e821725192c0f9c951180d17fcf52816dee1be391a2103bc1d143e61b5b5cdf39ec6ba14f73390aaf4ddd4889f991e7dc3990013f7de2253ae645221036c5d6e4f523bddce6ed5d674702f5079419dbcaad9427972f9cedb233829e4802102d90d573926e8895a1d67da9cce8da68b1fd5f4ab6e2e5eeb63f82c12526a78192103a1fb0c561351c093b25d520e44b446e42eb7d701a87840e37feeda3dacd6029c53af024014b267532102164971e6d2c3413908d248abea9df87f59346a2d9a61a7c392219dde1d9e042721032c1fe51e85ac21f69a60e14377fb82d2eb9c18bb563c585e7837dbcbf2c64bd221029cc0226db529c616a8d4d931e4381fcdacaf52b0a7552f00d72e12926841c4df21036c1c915e1db19c49704df0237f86149dd4893788fa8074b35bff03bfb95afcd621032064a75279bc622db8e67652d007b378dad7518b18b1e5f12a2ff235fdb7aedb2103195c1b78119e9f6f896fd233046aae4a7eedaeafedbc02884f74f133acdf956656ae6807004730440220532c44c756f860e6433805bf3d8d0e4075ba50cd82c882c11083116ff2b1b474022027755522c24e5d3da0e96173244810464cf1889590794b4544e48fe050e3bcef01473044022049c63f4cefef2888a3e6ea6ddbd3c3eff48e64ca0ff7d567ac0b573426c0f5d5022077879d492362d6c89608a885d0c6a5058e6acce468b59b8c607a9344b302d77601000000fda801522102c553b9bd687dd7899a472849cb7f3bb328d8f1003663269b3191f95dfb23da542103fdac07fd5bf311fe26db85e938a229c6c0f28b6805cb33be63dd75f11393f2a4210231344ba62499197c103a80b57c08ab7e3b0213f94a7d288fb6e152d10bfaa81253ae64522103e2e9e9b53e2ae5f9bba8fb53b095baa0382fdbc26d55e5072355b1b878e95af6210227c1d77c9f540b6087b5147f09887455b3c9e3b19a087cb2ed38ceb81f01c18c2102558cf6331740668f282953ed26005e2794c1f9a84d64c0154cb833df27dd933c53af024014b267532103e403af751f9a9d602748095ee51dafe356a8660ec692764538fc94a6f69f45902102446c27fe51c14a2e9b65b9b980dc2b7dc1df9b57962aaa466bff262e27a137572102b82094ef8976e96a8837f4afc773582bacc8f5c94d022a22aa398fb0217f054a21034dccbf51fe1ec8bad523daf9ba9a8609a0746037e191d6a39af1a340c203de77210241923c51f389928055b5270dd8964195687d11eb66a6a464abe2927af08985d52103ca4d25ce97c50b29ca0cd5c5f105e7b45cf516c38c3f7fa11e60a1e39badce0556ae6800000000"));
    // Block 974,953, tx e7b51bb99f3ed8a0a239670860c39e9c5dcccce27cd60bddd168a65a3cae0151: a Liquid
    // federation spend, 11-of-15 with a timelocked 2-of-3 recovery, 18 keys and 11 signatures, 7
    // unproven. The federation sweeps in batches (34 such inputs at block 962007), so 34 copies.
    CMutableTransaction liquid_one, liquid;
    BOOST_REQUIRE(DecodeHexTx(liquid_one, "010000000001016f72f85cac6ce9bef242b0fc934c614d7d64b372572bd2db1c6c5bca1a7f78270100000000ffffffff01a5212004000000002200206ffedd766bdb2a6e2155565a7883d6a8c0ea3f0e4ce113c046a838a4d64ee98d0d00483045022100e543438fa433f9174aee0fd1d87673b7bb3a0a0943849f75c33b256dbc7341d7022026a3dd62d9d789e5d615f968563b883653534cc259aaa9f06192d5f9d8f0915101483045022100fdd7ed43678b7495388d5fe2e98f48713300e75713141256d550ab76d15b1750022040e1114393ad7339a6da54e1d9765d3cf942409669f6cdfa8146b23776610fe401473044022073c13fcd875ed2fee558bc22cbbc16911f304b3f6ff22ff3898eca5c843041660220363ab8ea50634b92abbc93ca940a9487f9dcafd50b7c65846883a1ba716191f001483045022100e99359ce1768db56ac870582dacc4d66f1eccab8c968062f86e10db64b6740a5022054232a266c062574151b241f995d3406abafb566f403608e725f6b8b0acaf94701483045022100cd856ec625411bb738b0f3fae91a36503fd2cd5c11f7bc237ff8dce52b351eba02204f0f6173570dac4c0aa9b38e76637f8ce00679a4e92656ec8a834b3d71da6df2014730440220318ce7200575a24707a7eb63cdfac7b884d308b484ddf3836ba7f09241b299c3022077ea5e763cfad6a51d3143f0035537f32b284601654bd84094462812e3a753660147304402206bd573506e96e2a46a4e105a8cc4ffbf85e62044e6d1d67f00e9c4330ee2a5b70220074a688e2c4c450045019ddf209546f3923bdffae4d28312240469c93a262c6401473044022037e8762e7a9c840069256eeac386fcc64ec564cfb85a04f0de6ce495ebda5d1a0220664b011a754624452de6908af0705d5308d695caf8c375b3101d84c08292fdcd014730440220475a18ed3b58ab0bae1c7626525890c96f5ca1c81549ba8c43ece0e79c82910b02202d1171d542d28a58c833e983f2cd1122b4df0c3621da316a90431229d78e12f80147304402203c9c47aa2a497c73a8306b3b1c484fa03eb761b51d586c76f9138ebd500f49d10220426ea9b767a75adf977ae64a6d2d5012bb2ae1caeb03a31d56a376837f868e5301483045022100a65684b8a0b9c2309c0c2fa1e1417bf0a87694ce958494ba5cda3ef40770298f02206d8861c5114bfecf27fee6cfd2c351f8df7c68dd00acb7a0ae9e6b32182404ad01fd72025b21020e0338c96a8870479f2396c373cc7696ba124e8635d41b0ea581112b678172612103101440dac1411f7561dbcabedf1827b6517b4a78127c78fa5bc0f28d7f80c35821021fad939f956beae2e6765b450552f1a75236c8b7314ec30474d8f4978b252ab22103db6f3d90f9820cb7aa1c58f0ed84cca7a84bfe166e68061af1063834342c4c9d2102a4e1a9638d46923272c266631d94d36bdb03a64ee0e14c7518e49d2f29bc401021031c41fdbcebe17bec8d49816e00ca1b5ac34766b91c9f2ac37d39c63e5e008afb2102e323a079079582cf6bb68583df94bd68c9590e5904062b503ef5476109ad739e2103111cf405b627e22135b3b3733a4a34aa5723fb0f58379a16d32861bf576b0ec2210318f331b3e5d38156da6633b31929c5b220349859cc9ca3d33fb4e68aa08401742103230dae6b4ac93480aeab26d000841298e3b8f6157028e47b0897c1e025165de121035abff4281ff00660f99ab27bb53e6b33689c2cd8dcd364bc3c90ca5aea0d71a62103bd45cddfacf2083b14310ae4a84e25de61e451637346325222747b157446614c2103cc297026b06c71cbfa52089149157b5ff23de027ac5ab781800a578192d175462103d3bde5d63bdb3a6379b461be64dad45eabff42f758543a9645afd42f6d4248282103ed1e8d5109c9ed66f7941bc53cc71137baa76d50d274bda8d5e8ffbd6e61fe9a5fae736402801fb269522103aab896d53a8e7d6433137bbba940f9c521e085dd07e60994579b64a6d992cf79210291b7d0b1b692f8f524516ed950872e5da10fb1b808b5a526dedc6fed1cf29807210386aa9372fbab374593466bc5451dc59954e90787f08060964d95c87ef34ca5bb53ae6800000000"));
    for (uint32_t i{0}; i < 34; ++i) {
        liquid.vin.push_back(liquid_one.vin[0]);
        liquid.vin.back().prevout.n = i;
    }
    liquid.vout = liquid_one.vout;
    for (const auto& [mtx, unproven] : std::vector<std::pair<const CMutableTransaction*, size_t>>{{&vault, 10}, {&liquid, 7}}) {
        for (const CTxIn& txin : mtx->vin) {
            const auto& item{txin.scriptWitness.stack.back()};
            const UnprovenPubkeys count{CountUnprovenPubkeys(CScript(item.begin(), item.end()), &txin.scriptWitness, /*verified_keys=*/nullptr, /*bare_envelopes=*/true)};
            BOOST_CHECK_EQUAL(count.pubkeys - count.provable, unproven);
        }
        CCoinsViewCache coins{&dummy};
        AddP2WSHCoins(CTransaction{*mtx}, coins);
        const size_t on{first(*mtx, coins)};
        g_reject_unproven_keys = false;
        BOOST_CHECK_EQUAL(first(*mtx, coins), on);
        g_reject_unproven_keys = true;
    }

    // 10 unproven keys an input, each within its script's allowance of 10, add up past the floor: 3
    // an input, and the keys past the transaction's 16 are data, 33 bytes each, in P2WSH, P2SH-P2WSH
    // and P2SH alike
    for (const int kind : {0, 1, 2}) {
        CCoinsViewCache coins{&dummy};
        CMutableTransaction tx;
        AddMultisigInputs(tx, coins, 1, 11, 326, kind);
        const size_t keys{326 * (10 - floor_keys)};
        BOOST_CHECK_EQUAL(first(tx, coins), (keys - tx_keys) * 33);
        // It is its own switch: -rejectfakemultisig=0 leaves it on, -rejectunprovenkeys=0 counts none of it
        g_reject_fake_multisig = false;
        BOOST_CHECK_EQUAL(first(tx, coins), (keys - tx_keys) * 33);
        g_reject_fake_multisig = true;
        g_reject_unproven_keys = false;
        BOOST_CHECK_EQUAL(first(tx, coins), 0U);
        g_reject_unproven_keys = true;
    }

    // Spending one address again counts each input, since each leaves its keys unproven again: six
    // inputs are 18 keys past the floor, 2 past the transaction's 16
    {
        CCoinsViewCache coins{&dummy};
        CMutableTransaction tx;
        AddMultisigInputs(tx, coins, 1, 11, 6, /*kind=*/0, /*same_script=*/true);
        BOOST_CHECK_EQUAL(first(tx, coins), 2U * 33);
    }

    // The boundary, however the inputs share it: five inputs of 3 and one of 1 are 16 and count nothing,
    // one more of 1 is 17, one key of 33 bytes
    {
        CCoinsViewCache coins{&dummy};
        CMutableTransaction tx;
        AddMultisigInputs(tx, coins, 1, 11, 5);
        AddMultisigInputs(tx, coins, 1, 9, 1);
        BOOST_CHECK_EQUAL(first(tx, coins), 0U);
        AddMultisigInputs(tx, coins, 1, 9, 1);
        BOOST_CHECK_EQUAL(first(tx, coins), 33U);
    }

    // The recount counts the keys a signature verified against, and only adds: the last key verified
    // leaves the same 10 unproven, nothing verified leaves all 11
    {
        CCoinsViewCache coins{&dummy};
        CMutableTransaction mtx;
        AddMultisigInputs(mtx, coins, 1, 11, 100);
        const CTransaction tx{mtx};
        std::vector<VerifiedKeys> last(tx.vin.size()), none(tx.vin.size());
        for (size_t i{0}; i < tx.vin.size(); ++i) {
            const auto& script{tx.vin[i].scriptWitness.stack.back()};
            last[i].keys.emplace(script.end() - 2 - 33, script.end() - 2);
            last[i].sigs.insert(tx.vin[i].scriptWitness.stack[1]);
        }
        const auto outputs{DataOutputBytes(tx, &coins)};
        std::vector<DatacarrierInputCache> cache;
        const size_t static_first{DatacarrierBytes(tx, coins, outputs, nullptr, &cache).first};
        BOOST_CHECK_EQUAL(static_first, (100 * (10 - floor_keys) - tx_keys) * 33);
        BOOST_CHECK_EQUAL(DatacarrierBytes(tx, coins, outputs, &last, &cache).first, static_first);
        // With nothing verified the per-script rule counts one key an input (11 past its 10) too, and
        // -rejectunverifiedwitness the 72 byte signature past its 42
        BOOST_CHECK_EQUAL(DatacarrierBytes(tx, coins, outputs, &none, &cache).first, (100 * (11 - floor_keys) - tx_keys) * 33 + 100 * 33 + 100 * (72 - UNVERIFIED_WITNESS_ALLOWANCE));
    }
}

BOOST_AUTO_TEST_CASE(tx_DataOutputBytes)
{
    // Block 965,224, tx f93ee9d2a8d6fc0dce7889732d8e288ca64dacfe4c94c6cd76eb85037daea09c:
    // an "ACME" payload in four P2WSH outputs at 330 sat (OLGA framing with a
    // different magic), then a taproot and two P2WPKH change outputs.
    CMutableTransaction acme_mtx;
    BOOST_REQUIRE(DecodeHexTx(acme_mtx, "02000000000104478044ee1b430fea5cb8ff1671b670ef9c5b9ae32eea5baef589514ec0a899e60800000000fdffffffbfc7b0134900db70018a0df2fad0f1e5e142213697e8117900f3a8c5937961eb0200000000fdffffffa5296edb74af3c092e4242f47ebb49e6935b84b5ff8b555dc1df205342a17f570200000000fdffffffb37dc44d0fda93e76e10a567b6e30ff16bc0dd84795210b5de9c70ce61026d3a0000000000fdffffff074a01000000000000220020007741434d4501001400789c0160009fff0110000c464f524745544d454b4e4f4a0100000000000022002054020400080000000000000001030800010004100000050800010006080001004a0100000000000022002007100009746578742f68746d6c08110020780f09eb3c8c53dc0a91ed8777c5194a01000000000000220020d06576f8bfe44a149acd6a56bcc81dca9ef91f18abe4cf51a6000000000000001e24000000000000225120f76c46bc64b22b4643971b7b6f93a552bd99b62ed2903fe7903ba74c8a9938df7803000000000000160014b9034eaf3a6cadd9b8687bdc95fa4e2e696ad349d403000000000000160014f05ca0933738059e830756042263a8d8182b9f24024830450221008bc36479a37702f5abc206931f39efcde9d1f98561ebe3733e97478205c4168a022032a6ba41e4609d7be2dd6120a2f24a10160c7caab3a7721b80b13c1e008e453401210273756d05687e8d9a4002940e915bf699c587553859e88a5b5870c5dce6f87f2f0247304402203a2c81569bef2606deccc47c5968b5f07c3a69fa2e6a060098f78be002d96f3702206a10ffda52252ba0c05c3d9ae92181e3d7806e3de5eb390c9bd6c2e508584c8b01210273756d05687e8d9a4002940e915bf699c587553859e88a5b5870c5dce6f87f2f02483045022100edd2b635984b47243124c6aa4bb30b25940f1bfba3d80af0207574a70911a69902206907be25d22a94746bf49d72f61c17a154cce0beb46f13e2e920da028cfeef2601210273756d05687e8d9a4002940e915bf699c587553859e88a5b5870c5dce6f87f2f02473044022018898be34c777e2b8618fde94260a239085a60fe43b82a2e7d46f7f4476f43e50220373634c96189ee47fa639a134599fd31d8872c421f0f75532caec035e07eb6ff01210273756d05687e8d9a4002940e915bf699c587553859e88a5b5870c5dce6f87f2f00000000"));
    const CTransaction acme{acme_mtx};
    const std::vector<size_t> acme_expect{41, 41, 41, 41, 0, 0, 0};
    const auto acme_bytes{DataOutputBytes(acme)};
    BOOST_CHECK_EQUAL_COLLECTIONS(acme_bytes.begin(), acme_bytes.end(), acme_expect.begin(), acme_expect.end());

    // The whole-transaction count sees the same 164 bytes; the P2WPKH inputs add nothing.
    CCoinsView coins_dummy;
    CCoinsViewCache coins(&coins_dummy);
    const CScript acme_prevout_spk{CScript() << OP_0 << "f05ca0933738059e830756042263a8d8182b9f24"_hex};
    for (const CTxIn& txin : acme.vin) {
        coins.AddCoin(txin.prevout, Coin{CTxOut{1000, acme_prevout_spk}, 1, false}, false);
    }
    const auto acme_dcb{DatacarrierBytes(acme, coins, acme_bytes)};
    BOOST_CHECK_EQUAL(acme_dcb.first, 0U);
    BOOST_CHECK_EQUAL(acme_dcb.second, 164U);
    BOOST_CHECK_EQUAL(CalculateExtraTxWeight(acme, coins, 2 * WITNESS_SCALE_FACTOR, acme_bytes), 164 * WITNESS_SCALE_FACTOR);

    // An OLGA header that also trips a byte tell still counts its whole
    // payload (0x64 = 100 bytes, so four outputs), once: the detector covers
    // header and chunks, so DataOutputBytes leaves them all to it
    std::vector<unsigned char> stamp_header{0x00, 0x64, 's', 't', 'a', 'm', 'p', ':'};
    stamp_header.resize(32, 0);
    CMutableTransaction olga_mtx;
    for (const auto& program : {stamp_header, "e9f85819906b6bc0b5f5d902c68cd2298679883ce2b3f8552b029f462c0a0d17"_hex_v_u8, "becb6d3c0662dca214c45cde70e4ce022ade14bac12bfed3aa4811b5b3bde49f"_hex_v_u8, "e2c8d6303cf2cad3a00e0ec1b61aa1355c32dca119c357f5e7ad499781052e3f"_hex_v_u8}) {
        olga_mtx.vout.emplace_back(olga_mtx.vout.empty() ? 330 : 1000, CScript() << OP_0 << program);
    }
    const CTransaction olga{olga_mtx};
    const std::vector<size_t> olga_expect{0, 0, 0, 0};
    const auto olga_bytes{DataOutputBytes(olga)};
    BOOST_CHECK_EQUAL_COLLECTIONS(olga_bytes.begin(), olga_bytes.end(), olga_expect.begin(), olga_expect.end());
    BOOST_CHECK_EQUAL(DatacarrierBytes(olga, coins, olga_bytes).second, 164U);
    BOOST_CHECK_EQUAL(CalculateExtraTxWeight(olga, coins, 2 * WITNESS_SCALE_FACTOR, olga_bytes), 164 * WITNESS_SCALE_FACTOR);
    // The same stamp with its chunks at the threshold, the real layout: still
    // 164, not 164 plus three chunks caught by the dust run
    for (CTxOut& txout : olga_mtx.vout) txout.nValue = 330;
    const CTransaction olga_dust{olga_mtx};
    const auto olga_dust_bytes{DataOutputBytes(olga_dust)};
    BOOST_CHECK_EQUAL_COLLECTIONS(olga_dust_bytes.begin(), olga_dust_bytes.end(), olga_expect.begin(), olga_expect.end());
    BOOST_CHECK_EQUAL(DatacarrierBytes(olga_dust, coins, olga_dust_bytes).second, 164U);

    // Random 32-byte hashes and x-only keys (on and off the curve)
    const std::vector<unsigned char> hash_a{"e9f85819906b6bc0b5f5d902c68cd2298679883ce2b3f8552b029f462c0a0d17"_hex_v_u8};
    const std::vector<unsigned char> hash_b{"becb6d3c0662dca214c45cde70e4ce022ade14bac12bfed3aa4811b5b3bde49f"_hex_v_u8};
    const std::vector<unsigned char> hash_c{"e2c8d6303cf2cad3a00e0ec1b61aa1355c32dca119c357f5e7ad499781052e3f"_hex_v_u8};
    const std::vector<unsigned char> hash_d{"af6adc4480e64dd58e59424f43b6144267d1c4347a58ad0f09013fb9053b307b"_hex_v_u8};
    const std::vector<unsigned char> hash_e{"02c7539d864d18c81557338387d5300f60cb8cc75054c2cfc985ddc401269122"_hex_v_u8};
    const std::vector<unsigned char> key_on_a{"9f537de0a7f7403067880d3d62d3f8d20889c4f77b74b612406d7d5ce0a9b206"_hex_v_u8};
    const std::vector<unsigned char> key_on_b{"4d6abe64a78cd5dcb98a719490753a84a061274cc6f7ecefea0aedad967676ba"_hex_v_u8};
    const std::vector<unsigned char> key_on_c{"44d8f2d6c1d5f3d2b53fda185d92462adf0ec0f4a66a6e31680b731ddbca111d"_hex_v_u8};
    const std::vector<unsigned char> key_off{"4420f4cd273fe68ccc6df6aaf1bd40d6f879884882386754e2c2e55cfad0b0bb"_hex_v_u8};
    const auto p2wsh = [](const std::vector<unsigned char>& program) { return CScript() << OP_0 << program; };
    const auto p2tr = [](const std::vector<unsigned char>& key) { return CScript() << OP_1 << key; };
    const auto check = [](const CMutableTransaction& mtx, const std::vector<size_t>& expect) {
        const auto got{DataOutputBytes(CTransaction{mtx})};
        BOOST_CHECK_EQUAL_COLLECTIONS(got.begin(), got.end(), expect.begin(), expect.end());
    };
    CMutableTransaction t;

    // A Lightning commitment: two 330-sat anchors, to_local, to_remote, a small HTLC
    t.vout = {CTxOut{330, p2wsh(hash_a)}, CTxOut{330, p2wsh(hash_b)}, CTxOut{50000, p2wsh(hash_c)}, CTxOut{70000, p2wsh(hash_d)}, CTxOut{400, p2wsh(hash_e)}};
    check(t, {0, 0, 0, 0, 0});

    // A third P2WSH output at the same small value makes a data run
    t.vout = {CTxOut{330, p2wsh(hash_a)}, CTxOut{330, p2wsh(hash_b)}, CTxOut{330, p2wsh(hash_c)}, CTxOut{100000, p2wsh(hash_d)}};
    check(t, {41, 41, 41, 0});
    // Different values do not add up
    t.vout[2].nValue = 331;
    check(t, {0, 0, 0, 0});
    // Up to DATA_OUTPUT_RUN_MAX_VALUE, one below the smallest Lightning dust limit
    for (auto& txout : t.vout) txout.nValue = DATA_OUTPUT_RUN_MAX_VALUE;
    t.vout[3].nValue = 100000;
    check(t, {41, 41, 41, 0});
    for (auto& txout : t.vout) txout.nValue = DATA_OUTPUT_RUN_MAX_VALUE + 1;
    check(t, {0, 0, 0, 0});
    // A Lightning commitment with two anchors and two small HTLCs of different amounts
    t.vout = {CTxOut{330, p2wsh(hash_a)}, CTxOut{330, p2wsh(hash_b)}, CTxOut{400, p2wsh(hash_c)}, CTxOut{450, p2wsh(hash_d)}};
    check(t, {0, 0, 0, 0});
    // HTLCs can share one amount, from the smallest dust limit a channel can set (354 sat) up
    for (const CAmount htlc : {354, 360, 500, 546}) {
        t.vout = {CTxOut{330, p2wsh(hash_a)}, CTxOut{330, p2wsh(hash_b)}, CTxOut{htlc, p2wsh(hash_c)}, CTxOut{htlc, p2wsh(hash_d)}, CTxOut{htlc, p2wsh(hash_e)}};
        check(t, {0, 0, 0, 0, 0});
    }
    // The run counts distinct scripts: padding or consolidation that repeats
    // one script at the threshold is not a spread payload
    t.vout = {CTxOut{330, p2wsh(hash_a)}, CTxOut{330, p2wsh(hash_a)}, CTxOut{330, p2wsh(hash_a)}, CTxOut{330, p2wsh(hash_b)}};
    check(t, {0, 0, 0, 0});
    t.vout.emplace_back(330, p2wsh(hash_c));
    check(t, {41, 41, 41, 41, 41});
    // Small taproot runs are ordinals postage and are left to the curve check, and mixed types do not add up
    t.vout = {CTxOut{330, p2tr(key_on_a)}, CTxOut{330, p2tr(key_on_b)}, CTxOut{330, p2tr(key_on_c)}};
    check(t, {0, 0, 0});
    t.vout = {CTxOut{330, p2wsh(hash_a)}, CTxOut{330, p2wsh(hash_b)}, CTxOut{330, p2tr(key_on_a)}};
    check(t, {0, 0, 0});

    // Whatever their values, DATA_OUTPUT_SMALL_RUN or more distinct P2WSH or P2SH
    // scripts paid at most DATA_OUTPUT_SMALL_MAX_VALUE each are data: a BPUB funding
    const auto small_p2wsh = [](int64_t k) { return GetScriptForDestination(WitnessV0ScriptHash(CScript() << k)); };
    const auto small_p2sh = [](int64_t k) { return GetScriptForDestination(ScriptHash(CScript() << k)); };
    const auto small_run = [&](size_t count, CAmount value, CAmount step) {
        CMutableTransaction mtx;
        for (size_t k{0}; k < count; ++k) mtx.vout.emplace_back(value + CAmount(k) * step, small_p2wsh(k));
        return mtx;
    };
    const std::vector<size_t> small_counted(DATA_OUTPUT_SMALL_RUN, 41);
    const std::vector<size_t> small_none(DATA_OUTPUT_SMALL_RUN, 0);
    // 547 sat each, as the fundings since block 983,314 pay, or stepped by a sat
    check(small_run(DATA_OUTPUT_SMALL_RUN, 547, 0), small_counted);
    check(small_run(DATA_OUTPUT_SMALL_RUN, 547, 1), small_counted);
    check(small_run(DATA_OUTPUT_SMALL_RUN, DATA_OUTPUT_SMALL_MAX_VALUE - DATA_OUTPUT_SMALL_RUN + 1, 1), small_counted);
    // One output fewer is not a run
    check(small_run(DATA_OUTPUT_SMALL_RUN - 1, 547, 0), std::vector<size_t>(DATA_OUTPUT_SMALL_RUN - 1, 0));
    // Up to DATA_OUTPUT_SMALL_MAX_VALUE; an output paid more is not part of it
    check(small_run(DATA_OUTPUT_SMALL_RUN, DATA_OUTPUT_SMALL_MAX_VALUE, 0), small_counted);
    check(small_run(DATA_OUTPUT_SMALL_RUN, DATA_OUTPUT_SMALL_MAX_VALUE + 1, 0), small_none);
    t = small_run(DATA_OUTPUT_SMALL_RUN, 547, 0);
    t.vout.back().nValue = DATA_OUTPUT_SMALL_MAX_VALUE + 1;
    check(t, small_none);
    t.vout.emplace_back(547, small_p2wsh(DATA_OUTPUT_SMALL_RUN));
    std::vector<size_t> expect_small(DATA_OUTPUT_SMALL_RUN + 1, 41);
    expect_small[DATA_OUTPUT_SMALL_RUN - 1] = 0;
    check(t, expect_small);
    // It counts distinct scripts
    t = small_run(DATA_OUTPUT_SMALL_RUN, 547, 0);
    t.vout.back().scriptPubKey = t.vout.front().scriptPubKey;
    check(t, small_none);
    // P2SH outputs, which a P2SH-P2WSH spend reveals the same way, count in the same tally
    t = small_run(DATA_OUTPUT_SMALL_RUN / 2, 547, 0);
    for (size_t k{t.vout.size()}; k < DATA_OUTPUT_SMALL_RUN; ++k) t.vout.emplace_back(547, small_p2sh(k));
    expect_small.assign(DATA_OUTPUT_SMALL_RUN / 2, 41);
    expect_small.resize(DATA_OUTPUT_SMALL_RUN, 29);
    check(t, expect_small);
    t.vout.pop_back();
    check(t, std::vector<size_t>(DATA_OUTPUT_SMALL_RUN - 1, 0));
    // Taproot outputs are not part of it
    t = small_run(DATA_OUTPUT_SMALL_RUN - 1, 547, 0);
    t.vout.emplace_back(547, p2tr(key_on_a));
    check(t, small_none);
    // Two anchors, to_local, to_remote and 100 HTLCs, every one of them small:
    // 104 outputs, one short of the run
    t = CMutableTransaction{};
    t.vout = {CTxOut{330, small_p2wsh(0)}, CTxOut{330, small_p2wsh(1)}, CTxOut{DATA_OUTPUT_SMALL_MAX_VALUE, small_p2wsh(2)}, CTxOut{354, small_p2wsh(3)}};
    for (int64_t k{0}; k < 100; ++k) t.vout.emplace_back(354 + 5 * k, small_p2wsh(4 + k));
    check(t, std::vector<size_t>(t.vout.size(), 0));
    // At BOLT 2's limit, 483 HTLCs offered by each side, a commitment of small
    // HTLCs is past the run. Laid out as a commitment it is not counted; in any
    // other layout no output rule tells it from a funding
    t.vout.resize(4);
    for (int64_t k{0}; k < 2 * 483; ++k) t.vout.emplace_back(354 + k % 547, small_p2wsh(4 + k));
    expect_small.assign(t.vout.size(), 41);
    check(t, expect_small);
    t.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0}, CScript{}, 0x80123456);
    t.nLockTime = 0x20abcdef;
    BOOST_CHECK(IsLightningCommitmentShape(CTransaction{t}));
    check(t, std::vector<size_t>(t.vout.size(), 0));
    t.nLockTime = 0;
    check(t, expect_small);
    t = CMutableTransaction{};
    // An output paying a script the transaction spends is not counted, though it counts
    // toward the run; a run of nothing but such outputs counts nothing
    CMutableTransaction small_spend{small_run(DATA_OUTPUT_SMALL_RUN, 547, 0)};
    CCoinsViewCache small_coins(&coins_dummy);
    for (uint32_t k{0}; k < DATA_OUTPUT_SMALL_RUN; ++k) {
        small_spend.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), k});
        small_coins.AddCoin(small_spend.vin.back().prevout, Coin{CTxOut{1000, small_p2wsh(k)}, 1, false}, false);
    }
    std::vector<size_t> small_got{DataOutputBytes(CTransaction{small_spend}, &small_coins)};
    BOOST_CHECK_EQUAL_COLLECTIONS(small_got.begin(), small_got.end(), small_none.begin(), small_none.end());
    small_spend.vin.resize(1);
    small_got = DataOutputBytes(CTransaction{small_spend}, &small_coins);
    expect_small.assign(DATA_OUTPUT_SMALL_RUN, 41);
    expect_small[0] = 0;
    BOOST_CHECK_EQUAL_COLLECTIONS(small_got.begin(), small_got.end(), expect_small.begin(), expect_small.end());

    // A taproot key that is not on the curve can never be spent
    t.vout = {CTxOut{100000, p2tr(key_off)}};
    check(t, {41});
    t.vout = {CTxOut{100000, p2tr(key_on_a)}};
    check(t, {0});
    // Only the first DATA_OUTPUT_CURVE_CHECKS taproot outputs are checked
    t.vout.assign(DATA_OUTPUT_CURVE_CHECKS - 1, CTxOut{1000, p2tr(key_on_a)});
    t.vout.emplace_back(2000, p2tr(key_off));
    std::vector<size_t> capped(DATA_OUTPUT_CURVE_CHECKS, 0);
    capped.back() = 41;
    check(t, capped);
    t.vout.insert(t.vout.begin(), CTxOut{1000, p2tr(key_on_b)});
    capped.assign(DATA_OUTPUT_CURVE_CHECKS + 1, 0);
    check(t, capped);

    // A transaction laid out as a Lightning commitment (BOLT 3): one input, the
    // obscured commitment number in nLockTime (top byte 0x20) and that input's
    // nSequence (top byte 0x80). It gets only the curve check and the dust run.
    const std::vector<unsigned char> run_hash{"e9f85819906b6bc0b5f5d902777777777777883ce2b3f8552b029f462c0a0d17"_hex_v_u8};
    const std::vector<unsigned char> repeat_hash{"5acb6d3c5a62dca25ac45cde5ae4ce025ade14ba5a2bfed35a4811b55abde49f"_hex_v_u8};
    const std::vector<unsigned char> run_keyhash{"f05ca09337333333333333042263a8d8182b9f24"_hex_v_u8};
    const std::vector<unsigned char> run_key_on{"9f537de0a7f7403067880d3d777777777777c4f77b74b612406d7d5ce0a9b200"_hex_v_u8};
    const std::vector<unsigned char> run_key_off{"9f537de0a7f7403067880d3d777777777777c4f77b74b612406d7d5ce0a9b201"_hex_v_u8};
    BOOST_CHECK(XOnlyPubKey{run_key_on}.IsFullyValid());
    BOOST_CHECK(!XOnlyPubKey{run_key_off}.IsFullyValid());
    CMutableTransaction commitment;
    commitment.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0}, CScript{}, 0x80123456);
    commitment.nLockTime = 0x20abcdef;
    BOOST_CHECK(IsLightningCommitmentShape(CTransaction{commitment}));
    // Anchors at 330 sat, one with a run; an HTLC with a repeated byte; a
    // small static to_remote balance with a run in its 20-byte hash; to_local
    commitment.vout = {CTxOut{330, p2wsh(run_hash)}, CTxOut{330, p2wsh(hash_b)}, CTxOut{1000, p2wsh(repeat_hash)}, CTxOut{900, CScript() << OP_0 << run_keyhash}, CTxOut{70000, p2wsh(hash_c)}};
    check(commitment, {0, 0, 0, 0, 0});
    // The same outputs in any other layout: each tell counts, and marks the
    // other outputs of its type and value
    const std::vector<size_t> told{41, 41, 41, 29, 0};
    CMutableTransaction other{commitment};
    other.nLockTime = 0x21abcdef;
    BOOST_CHECK(!IsLightningCommitmentShape(CTransaction{other}));
    check(other, told);
    other.nLockTime = 0;
    check(other, told);
    other = commitment;
    other.vin[0].nSequence = 0x7f123456;
    BOOST_CHECK(!IsLightningCommitmentShape(CTransaction{other}));
    check(other, told);
    other.vin[0].nSequence = CTxIn::MAX_SEQUENCE_NONFINAL;
    check(other, told);
    other = commitment;
    other.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 1}, CScript{}, 0x80123456);
    BOOST_CHECK(!IsLightningCommitmentShape(CTransaction{other}));
    check(other, told);
    // Every value of the 24 bits each field keeps for the commitment number
    commitment.nLockTime = 0x20000000;
    commitment.vin[0].nSequence = 0x80000000;
    check(commitment, {0, 0, 0, 0, 0});
    commitment.nLockTime = 0x20ffffff;
    commitment.vin[0].nSequence = 0x80ffffff;
    check(commitment, {0, 0, 0, 0, 0});
    // A taproot channel's keys are on the curve, and a tell in one is not counted
    commitment.vout = {CTxOut{330, p2tr(run_key_on)}, CTxOut{330, p2tr(key_on_a)}, CTxOut{50000, p2tr(key_on_b)}};
    check(commitment, {0, 0, 0});
    other = commitment;
    other.nLockTime = 0;
    check(other, {41, 41, 0});
    // The curve check and the dust run still apply to the layout: no
    // commitment has a taproot key off the curve or a third P2WSH output at
    // one value of DATA_OUTPUT_RUN_MAX_VALUE or less
    commitment.vout = {CTxOut{330, p2tr(run_key_off)}, CTxOut{50000, p2tr(key_on_b)}};
    check(commitment, {41, 0});
    commitment.vout = {CTxOut{330, p2wsh(hash_a)}, CTxOut{330, p2wsh(hash_b)}, CTxOut{330, p2wsh(hash_c)}, CTxOut{50000, p2wsh(hash_d)}};
    check(commitment, {41, 41, 41, 0});

    // Eight of one byte value trips the multiplicity tell, seven do not
    std::vector<unsigned char> program{hash_a};
    for (size_t k{0}; k < 8; ++k) program[4 * k] = 0x5a;
    t.vout = {CTxOut{1000, p2wsh(program)}};
    check(t, {41});
    program = hash_a;
    for (size_t k{0}; k < 7; ++k) program[4 * k] = 0x5a;
    t.vout = {CTxOut{1000, p2wsh(program)}};
    check(t, {0});

    // Six identical bytes in a row trip the run tell, five do not
    std::vector<unsigned char> run6{hash_b};
    std::fill(run6.begin() + 10, run6.begin() + 16, 0x77);
    t.vout = {CTxOut{1000, p2wsh(run6)}};
    check(t, {41});
    program = hash_b;
    std::fill(program.begin() + 10, program.begin() + 15, 0x77);
    t.vout = {CTxOut{1000, p2wsh(program)}};
    check(t, {0});

    // The tells judge outputs of DATA_OUTPUT_TELL_MAX_VALUE or less. Above it an
    // output is not counted however its script looks
    t.vout = {CTxOut{DATA_OUTPUT_TELL_MAX_VALUE, p2wsh(run6)}};
    check(t, {41});
    t.vout[0].nValue = DATA_OUTPUT_TELL_MAX_VALUE + 1;
    check(t, {0});
    // Block 983,791, tx 5f69df7c7c98884d305d15291fe1d3c08042cb2b4680e4489894454551b4af7a:
    // a P2WSH output of 0.0275 BTC whose program is a bit pattern, the one output
    // above 546 sat a tell caught from block 961,640 to 985,220
    t.vout = {CTxOut{2750000, p2wsh("e80006800040000b800000000a0000e000080000f8000a000058000700002800"_hex_v_u8)}};
    check(t, {0});
    t.vout[0].nValue = DATA_OUTPUT_TELL_MAX_VALUE;
    check(t, {41});

    // A caught chunk marks its siblings of the same type and value, nothing else
    t.vout = {CTxOut{1000, p2wsh(hash_c)}, CTxOut{1000, p2wsh(run6)}, CTxOut{1000, p2wsh(hash_d)}, CTxOut{2000, p2wsh(hash_e)}, CTxOut{1000, p2tr(key_on_a)}};
    check(t, {41, 41, 41, 0, 0});

    // 20-byte hashes get the same tells, and a random hash at the same value is
    // marked as its sibling, at another value not
    std::vector<unsigned char> padded20(hash_a.begin(), hash_a.begin() + 20);
    std::fill(padded20.begin() + 11, padded20.end(), 0xff);
    const CScript padded_p2wpkh{CScript() << OP_0 << padded20};
    const CScript p2wpkh{CScript() << OP_0 << std::vector<unsigned char>(hash_a.begin(), hash_a.begin() + 20)};
    t.vout = {CTxOut{294, padded_p2wpkh}, CTxOut{294, p2wpkh}};
    check(t, {29, 29});
    t.vout = {CTxOut{294, padded_p2wpkh}, CTxOut{500, p2wpkh}};
    check(t, {29, 0});
    // The all-zero hash is the conventional burn address, not a payload, and marks no siblings
    const CScript burn{CScript() << OP_0 << std::vector<unsigned char>(20, 0)};
    const CScript burn_p2pkh{CScript() << OP_DUP << OP_HASH160 << std::vector<unsigned char>(20, 0) << OP_EQUALVERIFY << OP_CHECKSIG};
    t.vout = {CTxOut{294, burn}, CTxOut{294, p2wpkh}, CTxOut{546, burn_p2pkh}};
    check(t, {0, 0, 0});

    // Block 976,048, tx e2031ff1826b019dd59ece1bf1b20cb2ab43c63c2de674f5d8275b246d5319d0:
    // spends from the vanity address 11111119536NnU2vPAvoQhvkheQ8ejYJ, whose hash
    // starts with six zero bytes, and pays change back to it. The tells skip up to
    // DATA_OUTPUT_VANITY_ZEROS leading zero bytes, so paying it is not data, whoever
    // pays it and whatever coins they spend.
    CMutableTransaction vanity_mtx;
    BOOST_REQUIRE(DecodeHexTx(vanity_mtx, "02000000010387f422907c82855e4e53f8684610ed1ce82a989fa6d7220ca264fc79e9c24d010000006a47304402206d1b0c9185144d8265912f6604286e5c00b55a5f7c6212af53580ad7b20bf9cb0220589565b65bd13413ea639f7e357469c8abee7584c780974c4dcf5033c80643ec012102256dc642d51313476a3d419ae000f711761e72588f0427a3d48a1b3ff81eb0a9fdffffff02ec660000000000001976a914007e89662caa492338b6de553ba80de8b24c435388ac75dc0200000000001976a914000000000000c28e3cf80c3f84064ab17a0593b588ac2ece0e00"));
    const CTransaction vanity{vanity_mtx};
    const auto vanity_spk_bytes{"76a914000000000000c28e3cf80c3f84064ab17a0593b588ac"_hex_v_u8};
    const CScript vanity_spk(vanity_spk_bytes.begin(), vanity_spk_bytes.end());
    BOOST_CHECK(vanity.vout[1].scriptPubKey == vanity_spk);
    const std::vector<size_t> vanity_real{0, 0};
    const auto vanity_no_view{DataOutputBytes(vanity)};
    BOOST_CHECK_EQUAL_COLLECTIONS(vanity_no_view.begin(), vanity_no_view.end(), vanity_real.begin(), vanity_real.end());
    // Its outputs are above DATA_OUTPUT_TELL_MAX_VALUE; at values the tells judge, the same
    t = vanity_mtx;
    t.vout[0].nValue = 600;
    t.vout[1].nValue = 700;
    check(t, vanity_real);
    CCoinsViewCache vanity_coins(&coins_dummy);
    vanity_coins.AddCoin(vanity.vin[0].prevout, Coin{CTxOut{214264, vanity_spk}, 1, false}, false);
    const auto vanity_bytes{DataOutputBytes(vanity, &vanity_coins)};
    BOOST_CHECK_EQUAL_COLLECTIONS(vanity_bytes.begin(), vanity_bytes.end(), vanity_real.begin(), vanity_real.end());
    BOOST_CHECK_EQUAL(DatacarrierBytes(vanity, vanity_coins, vanity_bytes).second, 0U);
    CCoinsViewCache other_coins(&coins_dummy);
    other_coins.AddCoin(vanity.vin[0].prevout, Coin{CTxOut{214264, burn_p2pkh}, 1, false}, false);
    const auto other_bytes{DataOutputBytes(vanity, &other_coins)};
    BOOST_CHECK_EQUAL_COLLECTIONS(other_bytes.begin(), other_bytes.end(), vanity_real.begin(), vanity_real.end());
    // Seven leading zero bytes are skipped too, and the zeros are not counted
    // toward the multiplicity tell; eight are judged in full and make a run
    const auto p2pkh = [](const std::vector<unsigned char>& hash) { return CScript() << OP_DUP << OP_HASH160 << hash << OP_EQUALVERIFY << OP_CHECKSIG; };
    t.vout = {CTxOut{600, p2pkh("00000000000000c8e3cf8000c3f8406ab17a0593"_hex_v_u8)}, CTxOut{700, p2pkh("0000000000000000e3cf80c3f84064ab17a0593b"_hex_v_u8)}};
    check(t, {0, 29});
    // Zero bytes after the start count like any other: the same hash with its
    // six zeros at the end is a run
    const CScript run_end_p2pkh{p2pkh("c28e3cf80c3f84064ab17a0593b5000000000000"_hex_v_u8)};
    t.vout = {CTxOut{600, vanity_spk}, CTxOut{700, run_end_p2pkh}};
    check(t, {0, 29});

    // An output that pays the script of a coin the transaction spends is not
    // counted even when its hash looks like data: the spender holds that script
    CCoinsViewCache spent_coins(&coins_dummy);
    spent_coins.AddCoin(vanity.vin[0].prevout, Coin{CTxOut{214264, run_end_p2pkh}, 1, false}, false);
    t = vanity_mtx;
    t.vout = {CTxOut{600, vanity_spk}, CTxOut{600, run_end_p2pkh}};
    std::vector<size_t> got{DataOutputBytes(CTransaction{t}, &spent_coins)};
    std::vector<size_t> expect{0, 0};
    BOOST_CHECK_EQUAL_COLLECTIONS(got.begin(), got.end(), expect.begin(), expect.end());
    BOOST_CHECK_EQUAL(DatacarrierBytes(CTransaction{t}, spent_coins, got).second, 0U);
    // Paying the spent script exempts that output only: a data output beside it
    // still counts, and the exempt output is not marked as its sibling
    const CScript padded_p2pkh{p2pkh(padded20)};
    t.vout = {CTxOut{600, run_end_p2pkh}, CTxOut{600, padded_p2pkh}};
    got = DataOutputBytes(CTransaction{t}, &spent_coins);
    expect = {0, 29};
    BOOST_CHECK_EQUAL_COLLECTIONS(got.begin(), got.end(), expect.begin(), expect.end());
    // A spent script still counts toward a dust run, so it cannot break one up
    CCoinsViewCache run_coins(&coins_dummy);
    run_coins.AddCoin(vanity.vin[0].prevout, Coin{CTxOut{330, p2wsh(hash_a)}, 1, false}, false);
    t.vout = {CTxOut{330, p2wsh(hash_a)}, CTxOut{330, p2wsh(hash_b)}, CTxOut{330, p2wsh(hash_c)}};
    got = DataOutputBytes(CTransaction{t}, &run_coins);
    expect = {0, 41, 41};
    BOOST_CHECK_EQUAL_COLLECTIONS(got.begin(), got.end(), expect.begin(), expect.end());
    // Two inputs spending one script and one spending another exempt every output
    // that pays either script, and nothing else; the third input's script looks
    // like data, so it is only exempt if that input is still looked up
    const COutPoint second{vanity.vin[0].prevout.hash, vanity.vin[0].prevout.n + 1};
    const COutPoint third{vanity.vin[0].prevout.hash, vanity.vin[0].prevout.n + 2};
    CCoinsViewCache many_coins(&coins_dummy);
    many_coins.AddCoin(vanity.vin[0].prevout, Coin{CTxOut{1000, run_end_p2pkh}, 1, false}, false);
    many_coins.AddCoin(second, Coin{CTxOut{1000, run_end_p2pkh}, 1, false}, false);
    many_coins.AddCoin(third, Coin{CTxOut{1000, p2wsh(run6)}, 1, false}, false);
    t.vin = {vanity.vin[0], CTxIn{second}, CTxIn{third}};
    t.vout = {CTxOut{600, run_end_p2pkh}, CTxOut{600, padded_p2pkh}, CTxOut{600, run_end_p2pkh}, CTxOut{600, p2wsh(run6)}};
    got = DataOutputBytes(CTransaction{t}, &many_coins);
    expect = {0, 29, 0, 0};
    BOOST_CHECK_EQUAL_COLLECTIONS(got.begin(), got.end(), expect.begin(), expect.end());
    t.vin = {vanity.vin[0]};
    // Only hash and key outputs are looked at, so a bare script that repeats a
    // spent coin's, such as bare multisig with data keys, counts as before
    std::vector<unsigned char> real_key{0x02}, data_key{0x03};
    real_key.insert(real_key.end(), hash_e.begin(), hash_e.end());
    data_key.insert(data_key.end(), 32, 'A');
    const CScript bare_multisig{CScript() << OP_1 << real_key << data_key << OP_2 << OP_CHECKMULTISIG};
    std::vector<std::vector<unsigned char>> bare_solutions;
    BOOST_CHECK(Solver(bare_multisig, bare_solutions) == TxoutType::MULTISIG);
    CCoinsViewCache bare_coins(&coins_dummy);
    bare_coins.AddCoin(vanity.vin[0].prevout, Coin{CTxOut{1000, bare_multisig}, 1, false}, false);
    t.vout = {CTxOut{1000, bare_multisig}};
    const auto bare_no_view{DataOutputBytes(CTransaction{t})};
    const auto bare_view{DataOutputBytes(CTransaction{t}, &bare_coins)};
    BOOST_CHECK_EQUAL_COLLECTIONS(bare_view.begin(), bare_view.end(), bare_no_view.begin(), bare_no_view.end());
    BOOST_CHECK(DatacarrierBytes(CTransaction{t}, bare_coins, bare_view) == DatacarrierBytes(CTransaction{t}, bare_coins, bare_no_view));
}

BOOST_AUTO_TEST_SUITE_END()
