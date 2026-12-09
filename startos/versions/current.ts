import { IMPOSSIBLE, VersionInfo } from '@start9labs/start-sdk'
import { rm } from 'fs/promises'
import { bitcoinConfFile } from '../fileModels/bitcoin.conf'

export const current = VersionInfo.of({
  version: '#plumb:29.5.1.18:0',
  releaseNotes: {
    en_US: `Plumb v29.5.1.knots20260508.plumb18, from the signed release tarball. It is built on Bitcoin Knots 29.5.1 and carries its consensus rules. It narrows -rejectfakeoutputs in two places: a transaction laid out as a Lightning commitment gets only two of its checks, and the checks for one byte value eight times in a hash or key, or a run of six identical bytes, judge only outputs of 1,000 sat or less. Operators behind a Lightning node should upgrade.`,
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
