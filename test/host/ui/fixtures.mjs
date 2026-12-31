import { spawnSync } from 'node:child_process'
import { compileAddonToKbc } from '../../../lang/compiler.ts'

const source = `count = 41
function on_action(ctx, action)
  if action.kind == "right" then count += 1
  elseif action.kind == "left" then count -= 1 end
  ui.invalidate()
end

function on_draw(ctx, ui, gfx)
  ui.hero(tostring(count), "Счётчик шагов", count)
  ui.footer("←", "Минус", "→", "Плюс", "G0", "Выход")
end`
const meta = { slug: 'counter', name: 'Счётчик', description: 'Шаги за день' }
const addon = compileAddonToKbc(source, meta)
const update = compileAddonToKbc(source.replace('count = 41', 'count = 78'), meta)
if (!update.ok) throw Error(update.errors.join('\n'))
if (!addon.ok) throw Error(addon.errors.join('\n'))
if (addon.debug.globals.count !== 0 || addon.bytecode.length > 1024) throw Error('Unexpected counter layout')
const drawPc = addon.debug.lines.find(entry => entry.line === 9)?.pc
if (!Number.isInteger(drawPc)) throw Error('Missing draw breakpoint')
const [exe, ...args] = process.argv.slice(2)
const result = spawnSync(exe, args, {
  input: Buffer.from(addon.bytecode).toString('base64') + '\n' + drawPc + '\n' +
    Buffer.from(update.bytecode).toString('base64') + '\n',
  stdio: ['pipe', 'inherit', 'inherit'],
})
if (result.error) throw result.error
process.exitCode = result.status ?? 1
