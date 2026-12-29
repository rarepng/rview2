import { mkdir, readFile, writeFile } from 'node:fs/promises'
import { dirname, parse } from 'node:path'

const FLAT = 4.0
const WIDE = 4.0
const THICK = 0.5
const KEEP = new Set<number>()
const DROP = new Set<number>()

type vec = [number, number, number]
type quat = [number, number, number, number]
type axis = 0 | 1 | 2
type aabb = [vec, vec]
type tag = Map<string, string>
type obj = { model: number, pos: vec, rot: vec }
type obb = { model: number, c: vec, q: quat, h: vec }

function die(msg: string): never {
	console.error(msg)
	process.exit(1)
}

const zip = (a: vec, b: vec, f: (x: number, y: number) => number): vec => [f(a[0], b[0]), f(a[1], b[1]), f(a[2], b[2])]
const add = (a: vec, b: vec): vec => zip(a, b, (x, y) => x + y)
const sub = (a: vec, b: vec): vec => zip(a, b, (x, y) => x - y)
const mean = (a: vec, b: vec): vec => zip(a, b, (x, y) => (x + y) / 2)
const cross = ([ax, ay, az]: vec, [bx, by, bz]: vec): vec => [ay * bz - az * by, az * bx - ax * bz, ax * by - ay * bx]

const qaxis = (k: axis, deg: number): quat => {
	const rad = deg * Math.PI / 360
	const q: quat = [0, 0, 0, Math.cos(rad)]
	q[k] = Math.sin(rad)
	return q
}

const qmul = ([ax, ay, az, aw]: quat, [bx, by, bz, bw]: quat): quat => [
	aw * bx + ax * bw + ay * bz - az * by,
	aw * by - ax * bz + ay * bw + az * bx,
	aw * bz + ax * by - ay * bx + az * bw,
	aw * bw - ax * bx - ay * by - az * bz,
]

const qorder = (rot: vec, ...ks: axis[]): quat => ks.map(k => qaxis(k, rot[k])).reduce(qmul)
const qinv = ([x, y, z, w]: quat): quat => [-x, -y, -z, w]

const qturn = ([x, y, z, w]: quat, v: vec): vec => {
	const t = cross([x, y, z], v)
	return add(v, zip(t, cross([x, y, z], t), (a, b) => 2 * (w * a + b)))
}

const gvec = ([x, y, z]: vec): vec => [-x, z, y]
const gquat = ([x, y, z, w]: quat): quat => [-x, z, y, w]
const ghalf = ([x, y, z]: vec): vec => [x, z, y]

const gbox = ({ model, pos, rot }: obj, [lo, hi]: aabb): obb => {
	const q = qorder(rot, 2, 0, 1)
	return {
		model,
		c: gvec(add(pos, qturn(q, mean(lo, hi)))),
		q: gquat(q),
		h: ghalf(zip(hi, lo, (a, b) => (a - b) / 2)),
	}
}

const plate = ([lo, hi]: aabb): aabb => {
	const dims = sub(hi, lo)
	const k = dims.lastIndexOf(Math.min(...dims)) as axis
	if (k === 2) return [[lo[0], lo[1], hi[2] - THICK], hi]
	if (dims[k] >= THICK) return [lo, hi]
	const c = (lo[k] + hi[k]) / 2
	return [lo.with(k, c - THICK / 2) as vec, hi.with(k, c + THICK / 2) as vec]
}

const hit = (org: vec, dir: vec, len: number, { c, q, h }: obb): number => {
	const o = qturn(qinv(q), sub(org, c))
	const d = qturn(qinv(q), dir)
	let tin = 0
	let tout = len
	for (const k of [0, 1, 2] as const) {
		const s = (-h[k] - o[k]) / d[k]
		const t = (h[k] - o[k]) / d[k]
		if (Math.min(s, t) > tin) tin = Math.min(s, t)
		if (Math.max(s, t) < tout) tout = Math.max(s, t)
	}
	return tin <= tout ? tin : Infinity
}

const num = (t: tag, key: string): number => {
	const val = Number(t.get(key) || (key.startsWith('rot') ? 0 : NaN))
	return Number.isFinite(val) ? val : die(`${t.get('id')}: ${key} is not a number`)
}

const xyz = (t: tag, key: 'pos' | 'rot'): vec => [num(t, `${key}X`), num(t, `${key}Y`), num(t, `${key}Z`)]

const [map, sizes, out] = process.argv.slice(2)
if (!out) die('node scripts/client/race/mapconv.mts <map> <sizes> <out>')
const [mtext, stext] = await Promise.all([readFile(map, 'utf8'), readFile(sizes, 'utf8')])

const [, nums = ''] = stext.split('gColAABB[20000][2][3]')
const tab = Float64Array.from(nums.matchAll(/-?\d+\.\d+/g).take(120000).map(([n]) => Number(n)))
if (tab.length < 120000) die(`only ${tab.length} numbers in the table, 120000 needed`)
const want = [-20.198669, -2.558288, -1.521530, 20.198669, 2.563659, 1.528469]
const have = tab.subarray(3458 * 6, 3459 * 6)
if (want.some((v, k) => v !== have[k])) die(`model 3458 is ${have.join(' ')}`)

const full = (m: number): aabb => {
	const [ax = 0, ay = 0, az = 0, bx = 0, by = 0, bz = 0] = tab.subarray(m * 6, m * 6 + 6)
	return [[ax, ay, az], [bx, by, bz]]
}

const size = (m: number): vec => {
	const [lo, hi] = full(m)
	return sub(hi, lo)
}

const known = (m: number): boolean => full(m).flat().some(v => v !== 0)

const stays = (m: number): boolean => {
	const [a, b] = size(m).toSorted((x, y) => x - y)
	return known(m) && !DROP.has(m) && (KEEP.has(m) || (a <= FLAT && b >= WIDE))
}

const tags = Map.groupBy(
	mtext.matchAll(/<(object|spawnpoint|racepickup)\s([^">]*(?:"[^"]*"[^">]*)*)>/g),
	([, name]) => name,
)

const pick = (name: string): tag[] => (tags.get(name) ?? []).map(([, , body]) =>
	new Map(body.matchAll(/([^\s="]+)="([^"]*)"/g).map(([, key, val]) => [key, val] as const)))

const objs = pick('object')
	.filter(t => t.get('collisions') !== 'false')
	.map((t): obj => ({ model: num(t, 'model'), pos: xyz(t, 'pos'), rot: xyz(t, 'rot') }))
const spawn = pick('spawnpoint').at(0) ?? die('no spawnpoint in the map')
const goals = pick('racepickup')
	.filter(t => t.get('type') === 'vehiclechange' && t.get('vehicle') === '425')
	.map(t => gvec(xyz(t, 'pos')))
const cans = pick('racepickup')
	.filter(t => t.get('type') === 'nitro')
	.map(t => gvec(xyz(t, 'pos')))

const uses = Map.groupBy(objs, o => o.model)
const good = new Set(uses.keys().filter(stays))
const raw = objs.filter(o => good.has(o.model)).map(o => gbox(o, plate(full(o.model))))
if (!raw.length) die('no box left')

const low = raw.map(b => b.c).reduce((a, c) => zip(a, c, Math.min))
const top = raw.map(b => b.c).reduce((a, c) => zip(a, c, Math.max))
const mid = mean(low, top)
const move = (b: obb): obb => ({ ...b, c: sub(b.c, mid) })
const boxes = raw.map(move)
const pos = sub(gvec(xyz(spawn, 'pos')), mid)
const rot = gquat(qorder(xyz(spawn, 'rot'), 2, 1, 0))
const ends = goals.map(g => sub(g, mid))
const nitro = cans.map(c => sub(c, mid))

const f4 = (v: number): string => v.toFixed(4)
const f7 = (v: number): string => v.toFixed(7)
const list = (...vals: (string | number)[]): string => `[${vals.join()}]`

const text = [
	'{"version":1,',
	`"name":${JSON.stringify(parse(map).name)},`,
	`"spawn":${list(...pos.map(f4), ...rot.map(f7))},`,
	`"kill":${f4(low[1] - mid[1] - 100)},`,
	`"finish":${list(...ends.map(e => list(...e.map(f4))))},`,
	`"nitro":${list(...nitro.map(e => list(...e.map(f4))))},`,
	'"boxes":[',
	boxes.map(b => list(b.model, ...b.c.map(f4), ...b.q.map(f7), ...b.h.map(f4))).join(',\n'),
	']}\n',
].join('\n')

await mkdir(dirname(out), { recursive: true })
await writeFile(out, text)

for (const [m, os] of [...uses].toSorted(([, a], [, b]) => b.length - a.length).slice(0, 60))
	console.log([
		String(os.length).padStart(6),
		String(m).padStart(6),
		...size(m).map(v => v.toFixed(2).padStart(9)),
		good.has(m) ? 'keep' : 'drop',
	].join(' '))

console.log(`objects with collisions: ${objs.length}`)
console.log(`boxes kept: ${boxes.length}`)
console.log(`finish points: ${ends.length}`)
console.log(`nitro points: ${nitro.length}`)
console.log(`middle: ${mid.map(f4).join(' ')}`)

const near = (bs: obb[], what: string): string | undefined => bs
	.map(b => [hit(pos, [0, -1, 0], 20, b), b.model] as const)
	.filter(([d]) => d < Infinity)
	.toSorted(([a], [b]) => a - b)
	.map(([d, m]) => `under the start: ${what} ${m}, ${d.toFixed(2)} m`)
	.at(0)

console.log(near(boxes, 'model')
	?? near(objs.filter(o => !good.has(o.model) && known(o.model)).map(o => move(gbox(o, full(o.model)))), 'dropped model')
	?? 'under the start: nothing')
