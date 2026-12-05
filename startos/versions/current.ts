import { IMPOSSIBLE, VersionInfo } from '@start9labs/start-sdk'
import { rm } from 'fs/promises'
import { bitcoinConfFile } from '../fileModels/bitcoin.conf'

export const current = VersionInfo.of({
  version: '#plumb:29.5.1.17:1',
  releaseNotes: {
    en_US: `Plumb v29.5.1.knots20260508.plumb17, from the signed release tarball, as in the plumb17 package. Package revision 1 fixes the Download UTXO Snapshot action: it now waits for the header of the snapshot's own base block, read from the file, before it loads the snapshot. Before, it waited for block 840,000's header, so a later snapshot such as 976,000 failed and was deleted when its download finished before the node had that block's header. Pruned installs get btc-rpc-proxy v0.8.4.`,
  },
  migrations: {
    up: async ({ effects }) => {},
    down: async ({ effects }) => {},
    other: {
      // `#knotsrdts` (the "Bitcoin Knots plus BIP-110" build) is being
      // retired. Users on it can move here; preserve their RDTS acceptance
      // so the consensusrules critical-task gate doesn't re-fire. No
      // `down` — `#knotsrdts` is being de-listed, so the inverse path
      // can't be selected by a user.
      ['^#knotsrdts:29.3']: {
        up: async ({ effects }) => {},
      },
      // Bitcoin Knots on the BLAKE2b chain (Retropex's #knots flavor). The
      // switch leaves the data volume and bitcoin.conf where they are, so
      // there is nothing to migrate here.
      // 29.4.1:1 is the first BLAKE2b build; #knots:29.4 builds before it
      // had the RDTS consent gate and may hold the legacy chain.
      ['>=#knots:29.4.1:1 <#knots:30.0:0']: {
        up: async ({ effects }) => {},
      },
      // Switching back hands the data to Knots 29.4.3:1, the first package
      // whose Knots holds a coinbase mined from block 979919 until RDTS
      // expires for 25,920 blocks, as Plumb does. Knots 29.4.2 releases it
      // after 100, so it would accept blocks Plumb rejects. Later Knots
      // packages run their own migrations from 29.4.3:1.
      ['=#knots:29.4.3:1']: {
        down: async ({ effects }) => {},
      },
    },
  },
})
  // Dependents written for the #knots flavor (BLAKE2b Fulcrum, Datum) accept
  // this release as the Knots it is built on: Leo Haf's package for Knots
  // 29.5 is 29.5.0:3. 29.4.3:1 and 29.4.2:3 stay for dependents pinned to them.
  .satisfies('#knots:29.5.0:3')
  .satisfies('#knots:29.4.3:1')
  .satisfies('#knots:29.4.2:3')
