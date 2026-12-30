// Feed real compiler output to the same validator used on the board.
import { spawnSync } from 'node:child_process'
import { compileAddonToKbc as build } from '../../lang/compiler.ts'
import { PLAYGROUND_PRESETS } from '../../lang/docs-data.ts'

const inputs = []
for (const { id, code } of PLAYGROUND_PRESETS) {
  const result = build(code)
  if (!result.ok) throw new Error(id + ' ' + result.errors.join(', '))
  const length = Buffer.alloc(4)
  length.writeUInt32LE(result.bytecode.length)
  inputs.push(length, result.bytecode)
}
const run = spawnSync(process.argv[2], [String(PLAYGROUND_PRESETS.length)], {
  input: Buffer.concat(inputs), stdio: ['pipe', 'inherit', 'inherit']
})
if (run.error) throw run.error
process.exitCode = run.status ?? 1
