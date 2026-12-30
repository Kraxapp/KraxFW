// Run the same bytecode and event stream through Preview and the firmware.
// All images, including the deliberate faults, are built by the pinned compiler.
import assert from 'node:assert/strict'
import { spawnSync } from 'node:child_process'
import { readFileSync } from 'node:fs'
import { compileAddonToKbc as build } from '../../../lang/compiler.ts'
import { Preview } from '../../../lang/preview.ts'

const inputs = []
const expected = []
const version = readFileSync(new URL('../../../include/BoardConfig.hpp', import.meta.url), 'utf8')
  .match(/kVersion\s*=\s*"([^"]+)"/)[1]
let count = 0

function word(n) {
  const b = Buffer.alloc(4)
  b.writeUInt32LE(n >>> 0)
  return b
}

function snapshot(vm) {
  const commands = vm.commands.filter(([name]) => name !== 'ui.footer' && name !== 'ui.toast')
  let qr = false
  const fields = []
  for (const [name, a, b] of commands) {
    if (name === 'gfx.qr') { qr ||= Boolean(a); fields.push(a) }
    if (name === 'gfx.text') fields.push(a)
    if (name === 'ui.hero' || (name === 'ui.card' && typeof a === 'string')) fields.push(a, b ?? '')
  }
  const footer = vm.commands.find(([name]) => name === 'ui.footer')
  if (footer) fields.push(...(footer.length === 2 ? ['', footer[1]] : footer.slice(1)))
  return [vm.peakGas, +vm.stopped, +vm.keepAwake, commands.length, +qr].join(',') +
    fields.map(v => '|' + Buffer.from(v).toString('hex')).join('')
}

const mount = [[0, 0]]
function compare(name, source, { events = mount, step = false, fault, slow = false } = {}) {
  const b = build(source)
  assert.deepEqual(b.errors, [], name + ': ' + b.errors.join(', '))
  const vm = new Preview(b)
  vm.firmwareVersion = version
  inputs.push(word(slow ? 2 : +step), word(events.length), word(b.bytecode.length), b.bytecode)
  count++
  for (const [event, clock] of events) {
    inputs.push(word(event), word(clock))
    vm.clock = clock
    if (event > 1) {
      vm.action = event === 2 ? 'select' : 'char'
      vm.char = event === 3 ? 'z' : ''
      vm.repeat = event === 4
    }
    const invoke = () => vm.run(event === 0 ? 'mount' : event === 1 ? 'tick' : 'action')
    if (fault) assert.throws(invoke, fault[0], name)
    else invoke()
    expected.push([name + ' @' + clock, slow ? 'error Hook time limit' : fault ? 'error ' + fault[1] : snapshot(vm)])
  }
}

function show(...exprs) {
  return exprs.map(e => 'gfx.text(' + e + ',0,0)').join('\n')
}

const events = [[0, 0], [1, 200], [2, 300], [3, 500], [4, 600], [1, 0x7ffffff0], [1, 0x80000010], [1, 0xffffffff], [1, 12]]
compare('integer and floating point', show('0xffffffff', '0x80000000 >> 31', '2147483647+1', '65537*65537',
  '-2147483648 % -1', '(-7) % 4', 'math.abs(-2147483648)', '1/3', '10000.25', '-5.123456',
  'math.floor(-1.25)', 'math.sqrt(81)', 'math.min(10,9.5)', 'math.max(1.0,12)', 'math.rand(1)', 'math.rand(9,8)'))
compare('loops', 'n=0\ns=-1\nfor i=2147483646,2147483647 do n+=1 end\n' +
  'for i=-2147483648,-2147483648,s do n+=1 end\nfor i=16777216.0,16777218 do n+=1 end\n' +
  'for i=1,5 do if i<4 then i=0 end n+=i end\n' + show('n'), { step: true })
compare('strings', 's="Ж🙂a"\n' + show('str.len(s)', 'str.sub(s,1,1)', 's[0]', 's[1]', 's[3]', 's[-1]',
  'str.sub(s,-5,2)', 'str.num(" +42 ")', 'str.num("-0x3f")', 'str.num("5x")', 'str.num("1e39")',
  'str.num("3.72")', 'str.num("2147483648")', 'str.num(" -2147483648 ")', 's .. "!"', 's < "Я"'))
compare('function calls', 'function add(a,b) return a+b end\nfunction twice(a) return add(a,a) end\n' +
  show('twice(add(3,5))', 'twice(10.5)', 'nil', 'true', 'false', 'true == 1', '1 == 1.0', 'true and 12 or 1'), { step: true })
compare('dynamic roots', 'root={tostring(7)}\nroot[1]=root\na=nil\nfor i=0,499 do a={i,tostring(i)} end\n' +
  show('root[1][0]', 'a[1]', 'tostring(root)', 'str.sub(a[1] .. "Ж🚀",3,2)', '#root'))
compare('allocation and concatenation', 's=""\nfor i=1,350 do s=str.sub(s .. "ж",1,22) end\n' +
  show('s', 's[0]', 's[20]', 'str.sub(s,20)', 's .. "!"'))
compare('system and input', 'function on_draw()\n' + show('sys.fw()', 'sys.millis()', 'input.kind()', 'input.ch()',
  'input.repeat()', 'ui.width()', 'ui.height()', 'ui.theme()', 'ui.theme("text")', 'gfx.rgb565(98,132,161)',
  'power.keep_awake(input.repeat())') + '\nend', { events })
compare('fresh input', show('input.kind()', 'input.ch()', 'input.repeat()'))
compare('KraxASM hooks', '.globals 3\n.fn on_tick 1\nLOAD_L 0\nSTORE_G 0\nRET\n' +
  '.fn on_action 3\nLOAD_L 1\nSTORE_G 1\nLOAD_L 2\nSTORE_G 2\nRET\n.fn on_draw\n' +
  [0, 1, 2].map(n => 'LOAD_G ' + n + '\nPUSH_I8 0\nPUSH_I8 0\nSYS gfx.text 3\nPOP\n').join('') + 'RET', { events, step: true })
compare('initialization and draw share a function', '.globals 1\n.entry on_draw\n.fn on_draw\n' +
  'LOAD_G 0\nPUSH_I8 1\nADD\nDUP\nSTORE_G 0\nPUSH_I8 0\nPUSH_I8 0\nSYS gfx.text 3\nRET', { step: true })
compare('initialization and mount share a function', '.globals 1\n.entry on_mount\n.fn on_mount\n' +
  'LOAD_G 0\nPUSH_I8 1\nADD\nDUP\nSTORE_G 0\nPUSH_I8 0\nPUSH_I8 0\nSYS gfx.text 3\nRET', { step: true })
compare('bounded display', 'draw\nui.hero("Перерыв на прогулку","Подсказка",28,2)\nui.card("Тест",nil)\n' +
  'ui.footer("F","Открыть","B","Назад","C","Дальше")\nend', { events })
compare('footer replacement', 'ui.footer("Показать время 12:34")\nwhen select\nui.footer("")\nend\ndraw\ntext(1)\nend', { events })
compare('store', 'n=0\nfunction on_tick(t)\nn+=1\nsave("state",n)\nend\nfunction on_draw()\n' +
  show('store.get("state","нет")', 'save("a=b","a=b")', 'store.get("a_b")', 'save("a=b",nil)', 'store.get("a=b",42)') + '\nend', { events })
compare('stop', 'function on_mount() sys.exit() end\nfunction on_draw() gfx.text("bad",0,0) end')
for (const s of ['', 'abc', 'Я'.repeat(39), 'a'.repeat(79), '1'.repeat(95), 'A'.repeat(96), 'Перерыв на прогулку']) {
  compare('QR ' + s.length, 'draw\n' + show('gfx.qr("' + s + '",1,2,96)') + '\nend', { events })
}
compare('independent QR slots', 'draw\n' + show('gfx.qr("first",0,2,90)', 'gfx.qr("second",120,2,90)',
  'gfx.qr("third",0,2,90)', 'gfx.qr("first",0,2,90)') + '\nend', { events })
compare('slow system calls across timer wrap', 'for i=0,4 do ui.width() end', { slow: true })
compare('slow compute across timer wrap', 'n=0\nfor i=1,300 do n+=i end', { slow: true })
compare('gas', 'while true do end', { fault: [/лимит/, 'Gas limit'] })
compare('calls', 'function recurse() return recurse() end\nrecurse()', { fault: [/стека/, 'Call overflow'] })
compare('locals', '.fn on_draw 0 200\nCALL f 0\n.fn f 0 57\nRET', { fault: [/локальных/, 'Local overflow'] })
compare('stack', '.fn on_draw\n' + 'PUSH_NIL\n'.repeat(127) + 'CALL f 0\n.fn f\nPUSH_TRUE\nPUSH_TRUE\nRET',
  { fault: [/стека/, 'Stack overflow'] })
compare('commands', 'draw\nfor i=1,129 do gfx.pixel(i,0,1) end\nend', { fault: [/команд/, 'Draw limit (128)'] })
compare('text pool', 'draw\n' + ('gfx.text("' + 'Ж'.repeat(48) + '",0,0)\n').repeat(9) + 'end',
  { fault: [/лимит текста/, 'Text limit (768 B)'] })

let seed = 0x4b424331
const nextWord = () => seed = (Math.imul(seed, 1664525) + 1013904223) | 0
const ops = ['+', '-', '*', '%', '>>', '<<', '&', '|', '^', '<', '>=', '==', '~=', '/']
for (let batch = 0; batch < 24; batch++) {
  const expr = ops.map(op => '(' + nextWord() + ') ' + op + ' (' + nextWord() + ')')
  compare('seeded expressions ' + batch, show(...expr))
}
compare('decimal ties', show('1.0625','1.1875','-1.3125','2.5625','10.125','11.375','-0.0078125','-75.625'))
const proc = spawnSync(process.argv[2], [], { input: Buffer.concat([word(count), ...inputs]), encoding: 'utf8',
  stdio: ['pipe', 'pipe', 'inherit'], timeout: 30000 })
if (proc.error) throw proc.error
assert.equal(proc.status, 0, 'native VM failed')
const rows = proc.stdout.trimEnd().split(/\r?\n/)
assert.equal(rows.length, expected.length)
for (const [i, [name, result]] of expected.entries()) assert.equal(rows[i], result, name)
console.log('Native VM and preview agree on ' + count + ' programs and ' + rows.length + ' event snapshots')
