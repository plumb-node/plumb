Plumb filters
=============

Generated from `plumb/filters.json` by `plumb/tools/gen-assets.py`; edit
those, not this file.

Each filter names where it came from. Most are Knots pull requests, merged
here at the commit we reviewed. A filter marked Plumb's own came from our own
research and has no Knots pull request; it is reviewed and ACKed on its pull
request here like any other, or, if it has none, before the release that
first ships it from its branch.

Most filters count bytes they recognize as data. Knots then applies its data
carrier rules to the count: with the default `-acceptnonstddatacarrier=0`,
any data outside an `OP_RETURN` output means the node does not relay or mine
the transaction, and `-datacarriersize` (42 bytes by default, 83 in Knots)
caps the total. `-rejecttokenmessages` instead refuses a token message it
recognizes, as part of Knots' `-rejecttokens`, which refuses Runes and
Counterparty the same way. The filters never touch block validity. A block
that contains one of these transactions is still valid and your node still
accepts it.

Every filter is on by default. To turn one off, add its line with `=0` to
`bitcoin.conf` (or pass it on the command line) and restart the node.
`-corepolicy` turns all of them off along with the rest of the Knots policy.
To see what is active, check the startup lines in `debug.log`:

```
grep "Plumb filter" ~/.bitcoin/debug.log
```


Fake output hashes and keys
---------------------------

Option `-rejectfakeoutputs`, default on, from [knots#389](https://github.com/bitcoinknots/bitcoin/pull/389) (upstream: open), in Plumb since `v29.4.2.knots20260508.plumb1`.

**What it rejects.** Data hidden in the hashes and keys of outputs. A real hash or x-only key looks random, so one byte value eight times in a program or a run of six identical bytes, past up to seven leading zero bytes, in an output of 1,000 sat or less, or a taproot key that is not on the curve marks it as data, along with its same-type, same-value siblings. P2WSH outputs at one value of 353 sat or less also count when they pay three or more different scripts in one transaction: file encoders pay every chunk the same dust amount, and below 354 sat, the smallest dust limit BOLT 2 allows a Lightning channel, a commitment has no P2WSH output but its 330-sat anchors, two at most. So do 105 or more P2WSH or P2SH outputs of 900 sat or less each to different scripts, at any values: the funding of a BPUB file, whose spend reveals each script as a multisig holding the file. A transaction laid out as a Lightning commitment (one input, nLockTime's top byte 0x20 and that input's nSequence's top byte 0x80) gets only the curve check and the 353-sat run, since a Lightning node has to be able to broadcast its commitment whatever its channel holds.

**What it leaves alone.** Payments to every address type, including vanity addresses whose hash or key starts with up to seven zero bytes, batched payments and pool payouts. The all-zero burn hash used by Stacks block commits is exempt, and so is an output that pays the script of a coin the transaction spends, such as change back to a vanity address.

**Example.** `f93ee9d2a8d6fc0dce7889732d8e288ca64dacfe4c94c6cd76eb85037daea09c` at block 965224: an ACME file, a run of P2WSH outputs at the 330 sat dust floor whose programs hold a compressed HTML file.

**Turn it off.** In `bitcoin.conf`:

```
rejectfakeoutputs=0
```

or `-rejectfakeoutputs=0` on the command line. The code is on the [`filter/rejectfakeoutputs`](https://github.com/plumb-node/plumb/tree/filter/rejectfakeoutputs) branch and in [knots#389](https://github.com/bitcoinknots/bitcoin/pull/389).


Bare data envelopes
-------------------

Option `-rejectbareenvelopes`, default on, from [knots#319](https://github.com/bitcoinknots/bitcoin/pull/319) (upstream: merged in Knots 29.4.3; the switch is Plumb's), in Plumb since `v29.4.2.knots20260508.plumb2`.

**What it rejects.** A run of data pushes dropped again with `OP_DROP` or `OP_2DROP`, the envelope shape inscriptions use when `OP_IF` is not available. The whole run counts as data, not only the last push.

**What it leaves alone.** Scripts that drop the result of an opcode, such as `<n> OP_CHECKSEQUENCEVERIFY OP_DROP` in timelocks. Only pushes followed by a drop count.

**Example.** `19782e5ae1ea872b2231f92400311e7e2f6d8259c4c0ecf18f056b977279d9eb` at block 963670: an 87 KB JPEG inscription in an ord envelope ended by `OP_2DROP`.

**Turn it off.** In `bitcoin.conf`:

```
rejectbareenvelopes=0
```

or `-rejectbareenvelopes=0` on the command line. The code is on the [`filter/rejectbareenvelopes`](https://github.com/plumb-node/plumb/tree/filter/rejectbareenvelopes) branch and in [knots#319](https://github.com/bitcoinknots/bitcoin/pull/319).


Fake multisig keys
------------------

Option `-rejectfakemultisig`, default on, from [knots#422](https://github.com/bitcoinknots/bitcoin/pull/422) (upstream: merged in Knots 29.4.3; the switch is Plumb's), in Plumb since `v29.4.2.knots20260508.plumb3`.

**Changed by [knots#470](https://github.com/bitcoinknots/bitcoin/pull/470)** (upstream: merged in Knots 29.5.1; the switch is Plumb's), since `v29.4.3.knots20260508.plumb9`. A key in a witness script (P2WSH, P2SH-wrapped P2WSH or a tapscript leaf) counts as proven only if a signature in the spend verified against it, so a signature check that never runs or fails harmlessly, such as one behind `OP_DEPTH OP_0NOTEQUAL OP_NOTIF` or one given an empty signature, proves nothing. `-rejectfakemultisig=0` turns it off with the rest of the rule.

**What it rejects.** File chunks dressed as public keys: a 1-of-15 multisig where one key signs and the other 14 each carry 31 bytes of a file. Keys that no signature in the spend can prove, beyond ten per script, count as data. Covers P2WSH, P2SH and tapscript `multi_a`.

**What it leaves alone.** Real multisig and vaults, which since the fork leave at most ten keys unsigned in a script (a 2-of-3 vault with timelocked recovery branches; a plain 2-of-3 leaves one), including federations spending 11-of-15.

**Known cost.** A Liquid federation spend through its 2-of-3 emergency branch leaves 16 keys unsigned and is refused. There has been one since the fork, `97f7d78b0b9ad4d47e150659c3091d905c3565fe7e6fd8977e4326b2b7af2270` at block 963410. Other nodes and miners still carry it.

**Example.** `7690b398fe92a6aacfe65b639f14f274733df205d61e06f9424e7744c313a6e5` at block 974241: a file in 475 inputs at 546 sat each, 474 of them a 1-of-15 multisig whose 14 unused keys are file chunks.

**Turn it off.** In `bitcoin.conf`:

```
rejectfakemultisig=0
```

or `-rejectfakemultisig=0` on the command line. The code is on the [`filter/rejectfakemultisig`](https://github.com/plumb-node/plumb/tree/filter/rejectfakemultisig) branch and in [knots#422](https://github.com/bitcoinknots/bitcoin/pull/422) and [knots#470](https://github.com/bitcoinknots/bitcoin/pull/470).


Token messages
--------------

Option `-rejecttokenmessages`, default on, from [knots#489](https://github.com/bitcoinknots/bitcoin/pull/489) (upstream: open, as part of `-rejecttokens`; the switch is Plumb's), in Plumb since `v29.4.2.knots20260508.plumb4`. It began as Plumb's own filter, [plumb#2](https://github.com/plumb-node/plumb/pull/2). [knots#64](https://github.com/bitcoinknots/bitcoin/issues/64) asked for filters like it.

**What it rejects.** Token operations written into an `OP_RETURN` that the Runes, Counterparty and OLGA checks of `-rejecttokens` do not match. A JSON object whose `"p"` field names the protocol is the BRC-20 format, which ico-20, crc-20 and others copy: `{"p":"ico-20","op":"mint","tick":"LEAF"}`. Omni Layer messages begin with `omni`. Most JSON mints on this chain are 41 or 42 bytes, under even a 42-byte `-datacarriersize`. The check runs under `-rejecttokens`, so `-rejecttokens=0` turns it off too.

**What it leaves alone.** Every other `OP_RETURN`: swap and bridge memos, Stacks block commits, Babylon staking, and random data that happens to start with `{`. The payload has to start as a JSON object with a top-level `"p"` member whose value is a string.

**Example.** `715863e04b618a6818eaec826b8ea900a75a43a5c22859c6b408c68246c4ebcb` at block 971661: the first ico-20 mint since the fork, `{"p":"ico-20","op":"mint","tick":"LEAF"}` in a 42-byte `OP_RETURN`.

**Turn it off.** In `bitcoin.conf`:

```
rejecttokenmessages=0
```

or `-rejecttokenmessages=0` on the command line. The code is on the [`filter/rejecttokenmessages`](https://github.com/plumb-node/plumb/tree/filter/rejecttokenmessages) branch and in [knots#489](https://github.com/bitcoinknots/bitcoin/pull/489).


Unverified witness items
------------------------

Option `-rejectunverifiedwitness`, default on, Plumb's own filter from [plumb#8](https://github.com/plumb-node/plumb/pull/8); there is no Knots pull request. In Plumb since `v29.5.knots20260508.plumb12`.

**What it rejects.** Data handed to a P2WSH, P2SH-P2WSH or tapscript spend as witness items that the script drops, or passes to a signature check that never runs. The padded fake-key reveals since block 981910 put 13 items of 64 bytes, dressed as signatures, behind `OP_SIZE 64 OP_EQUAL OP_NOTIF` and drop them; a tapscript at block 981837 drops 555 bytes with eight `OP_DROP`s. After the script check, an item counts unless a signature that verified, or the key it verified against, has the same bytes.

**What it leaves alone.** Signatures and the keys they verified against, copies of those keys, and up to 42 bytes per input that no signature verified: a hash preimage or a key a script only hashes, with a selector beside it. Of the 289,276 transactions mined from the fork through block 982560 that plumb11 relays and that carry witness item bytes on a P2WSH, P2SH-P2WSH or tapscript input, it refuses only the block 981837 tapscript.

**Example.** `3b92ecd5ce1d3e1f918dda4897c0cd65e8f927b5634805d2ebc3f20dbdabb81a` at block 981837: a tapscript leaf of eight `OP_DROP`s before one key, spent with 555 bytes of data in the items it drops.

**Turn it off.** In `bitcoin.conf`:

```
rejectunverifiedwitness=0
```

or `-rejectunverifiedwitness=0` on the command line. The code is on the [`filter/rejectunverifiedwitness`](https://github.com/plumb-node/plumb/tree/filter/rejectunverifiedwitness) branch and in [plumb#8](https://github.com/plumb-node/plumb/pull/8).


Unproven keys across inputs
---------------------------

Option `-rejectunprovenkeys`, default on, Plumb's own filter; it has no pull request, here or in Knots, and ships from its branch. In Plumb since `v29.5.1.knots20260508.plumb17`.

**What it rejects.** A file spread over many multisig inputs, in keys that no signature in the spend proves. `-rejectfakemultisig` counts such keys script by script, past 10 in each; this filter adds them up over the whole transaction. The unproven keys of each script past 7 go into the count, and every key past 16 counts 33 bytes. Covers P2WSH, P2SH and tapscript k-of-n, as `-rejectfakemultisig` does.

**What it leaves alone.** Real multisig. From the fork to block 983836 the widest real script left 10 keys unproven, a vault whose 2-of-3 has a timelocked 2-of-3 and a 3-of-6 behind it, spent one or two inputs to a transaction, and Liquid's 11-of-15 with its 2-of-3 recovery leaves 7, however many inputs a sweep has. Of the 234,470 transactions from block 961640 to 983836 that spend a multisig script and that cesspool.lol grades clean, it counts nothing in any.

**Known cost.** A transaction spending six or more inputs of a script that leaves 10 keys unproven, such as the vault above, is refused at the default `-datacarriersize`. None was mined from the fork to block 983836.

**Example.** `9567d324140372084df0ce82d0cdac41ff206368c56526e484b323dc36b3d47e` at block 983468: a BPUB file in 326 inputs, 325 of them a 1-of-11 multisig whose ten unsigned keys carry the file: 975 keys past 7, 959 past the transaction's 16, 31,647 bytes.

**Turn it off.** In `bitcoin.conf`:

```
rejectunprovenkeys=0
```

or `-rejectunprovenkeys=0` on the command line. The code is on the [`filter/rejectunprovenkeys`](https://github.com/plumb-node/plumb/tree/filter/rejectunprovenkeys) branch.


Lower data limits
-----------------

`-datacarriersize` and `-datacarrier` are Knots options and work the same way
on Plumb, except that Plumb starts `-datacarriersize` at 42, as Knots did
before it moved to 83 (Plumb reverts Knots commit 6323b42e07). `-corepolicy`
sets it back to 83. Each step down refuses more transactions, most of them
carrying a cross-chain swap or bridge memo. Measured over every non-coinbase
transaction from block 961640 to 975264 (3,278,236), with Plumb's filters on,
against Knots' 83:

| Setting | Also refuses | Data in them | With a swap or bridge memo |
|---------|-------------:|-------------:|---------------------------:|
| `-datacarriersize=42`, the default | 73,585 | 4.89 MB | 68,339 |
| `-datacarriersize=8` | 92,436 | 5.21 MB | 76,840 |
| `-datacarrier=0` | 92,913 | 5.21 MB | 76,844 |

The others at 42 include Stacks block commits and Babylon staking. Going from
42 to 0 refuses 19,328 more transactions that hold 0.32 MB more data. A 42-byte
limit lets most token mints on this chain through: 809 of the 860 JSON mints
are 41 or 42 bytes. `-rejecttokenmessages` refuses them at any size.
