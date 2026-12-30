// The physical test compares actual debugger values with the preview, not
// with an independently maintained bytecode fixture.
import { compileAddonToKbc } from '../../lang/compiler.ts'
import { Preview } from '../../lang/preview.ts'

const programs = {}
function compile(id, source, checkLine) {
  const built = compileAddonToKbc(source, { slug: 'runtime-test', name: 'Runtime test' })
  if (!built.ok) throw Error(built.errors.join('\n'))
  const pc = built.debug.lines.find(x => x.line === checkLine)?.pc
  if (checkLine && pc === undefined) throw Error('Missing breakpoint for ' + id)
  const vm = new Preview(built)
  if (id !== 'limit') vm.run('mount')
  const expected = Object.entries(built.debug.globals)
    .filter(([name]) => name !== 'done')
    .map(([name, slot]) => ({ name, slot, value: String(vm.globals[slot]) }))
  programs[id] = { bytes: Buffer.from(built.bytecode).toString('base64'), pc, expected }
}

const lines = [
  'visits = tonumber(loadValue("visits", "0")) + 1',
  'ok = save("visits",visits)',
  'read = loadValue("visits")',
  'count = 0',
  'slice = ""',
  'for j=1,300 do',
  '  local s = "пуск🚀" .. tostring(j)',
  '  slice = str.sub(s,4,1)',
  '  if slice == "🚀" and s[1] == "у" then count += 1 end',
  'end',
  'i = 3',
  'sum = 0',
  'for i=i,i+1,i-2 do sum += i end',
  'a = 1',
  'b = 2',
  'a,b = b,a',
  'wrap = 2147483647 + 1',
  // Require multiple 1 KiB transfers without spending extra gas on writes.
  ...Array.from({ length: 16 }, (_, i) => 'if false then save("unused", "' + 'x'.repeat(90) + i + '") end'),
  'done = true',
]
compile('stress', lines.join('\n'), lines.length)
compile('reload', 'visits=tonumber(loadValue("visits","0"))+1\nok=save("visits",visits)\nread=loadValue("visits")\ndone=true', 4)
compile('limit', 'x=0\nwhile true do x+=1 end')
compile('draw', 'function on_draw()\n gfx.clear(0)\n gfx.text(8,10,"Test",65535)\nend', 3)
compile('library', 'function unused() return 1 end')
process.stdout.write(JSON.stringify(programs))
