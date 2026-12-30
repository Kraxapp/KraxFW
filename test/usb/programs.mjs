// The physical test compares actual debugger values with the preview, not
// with an independently maintained bytecode fixture.
import { compileAddonToKbc } from '../../lang/compiler.ts'
import { OP } from '../../lang/isa.ts'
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
  'mask = 0x80000000 >> 31',
  'hex = 0xffffffff',
  'limits = 0',
  'for j=2147483647,2147483647 do limits+=1 end',
  'for j=16777216.0,16777218 do limits+=1 end',
  'digit = tostring(-0.0078125)',
  'tie = tostring(10.125)',
  'qr1 = gfx.qr("Первый",1,3,95)',
  'qr2 = gfx.qr("Второй",120,3,95)',
  'qrFull = gfx.qr("Третий",120,3,95)',
  'qrSame = gfx.qr("Первый",1,3,95)',
  'gfx.clear(0)',
  'qrLong = gfx.qr("' + 'X'.repeat(96) + '",1,3,95)',
  'third = tostring(1/3)',
  'large = tostring(10000.25)',
  'decimal = tostring(-5.123456)',
  'fraction = tostring(tonumber("1.125") + 0.125)',
  'nested = ""',
  'last = ""',
  'do',
  '  local root = {tostring(7)}',
  '  root[1] = root',
  '  local current = nil',
  '  for j=0,299 do current = {j, tostring(j)} end',
  '  nested = root[1][0]',
  '  last = current[1]',
  'end',
  // Require multiple 1 KiB transfers without spending extra gas on writes.
  ...Array.from({ length: 16 }, (_, i) => 'if false then save("unused", "' + 'x'.repeat(90) + i + '") end'),
  'done = true',
]
compile('stress', lines.join('\n'), lines.length)
compile('reload', 'visits=tonumber(loadValue("visits","0"))+1\nok=save("visits",visits)\nread=loadValue("visits")\ndone=true', 4)
compile('limit', 'x=0\nwhile true do x+=1 end')
compile('draw', 'function on_draw()\n gfx.clear(0)\n gfx.text("Test",8,10,"sm",65535)\nend', 3)
compile('library', 'function unused() return 1 end')
// An otherwise well-formed file with a correct CRC must still fail before rename.
const corrupt = compileAddonToKbc('.fn on_draw\nPUSH_NIL\nRET')
if (!corrupt.ok) throw Error(corrupt.errors.join('\n'))
corrupt.bytecode[corrupt.bytecode.length - corrupt.header.codeBytes] = OP.POP
programs.underflow = { bytes: Buffer.from(corrupt.bytecode).toString('base64') }
process.stdout.write(JSON.stringify(programs))
