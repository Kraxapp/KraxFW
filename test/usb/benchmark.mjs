// Feed identical images to multiple builds when comparing runtime changes.
import { compileAddonToKbc as build } from '../../lang/compiler.ts'
import { Preview } from '../../lang/preview.ts'

const tests = {
  compute: 'local s=0\nfor i=1,1400 do s+=i%17 end\ngfx.text(s,8,47)',
  heap: 'local a=nil\nfor i=1,470 do a={i,tostring(i) .. "Ж🚀"} end\ngfx.text(a[1],8,47)',
  qr: 'local ok=gfx.qr("QA · Перерыв на прогулку",6,4,96)\ngfx.text(ok,114,49)',
  mixed: 'local a=nil\nfor i=1,280 do a={i,tostring(i) .. "Ж🚀"} end\n' +
    'local s=0\nfor i=1,600 do s+=i%17 end\ngfx.text(a[1],114,68)\ngfx.text(s,114,50)\n' +
    'gfx.qr("QA · Перерыв на прогулку",6,4,96)',
}
const programs = {}
for (const [name, body] of Object.entries(tests)) {
  const b = build('frame=0\nfunction on_tick(t)\n frame+=1\nend\nfunction on_draw()\n gfx.clear(0)\n' +
    'gfx.text("QA",114,24)\n' + body + '\nend', { name: 'Krax QA', slug: 'krax-qa' })
  if (!b.ok) throw Error(b.errors.join('\n'))
  const vm = new Preview(b)
  vm.run('mount')
  vm.run('tick')
  programs[name] = { bytes: Buffer.from(b.bytecode).toString('base64'), gas: vm.peakGas, slot: b.debug.globals.frame }
}
process.stdout.write(JSON.stringify(programs))
