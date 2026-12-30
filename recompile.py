"""Compile a verified BLRP or BLRE image into C++ blocks. No runtime instruction decoder."""
import hashlib
from pathlib import Path
import struct
import sys

USA = "2d92a911d6e40aeedc5321fa4bc6e2d978146fb33fd879946f9ebefe6c4a3e83"
DIGEST = "5e09534a1f8685204cb26e70caceea3004b172a31852cb328c49df336060814d"


# Every gameplay read of the song's millisecond clock: highway, gems, beat lines, overdrive and event
# timers. Deadlines are stored by one site and compared by another, so all of them need the audio delay.
# True: hits, misses, held-note points and captured phrases, which also need the control delay.
# European addresses, grouped by how far earlier the same instruction sits in the US program.
# Left raw: 0x20a5734, because resuming writes the time it saves back into the clock.
CLOCK_READS = {
    0x3c: {0x2055300: False, 0x2056114: False},
    0x124: {0x209b978: True, 0x209e034: True, 0x209f3bc: True, 0x20a0324: True,
            0x209bcc0: False, 0x209c708: False, 0x209db08: False, 0x209dcbc: False, 0x209dcd4: False, 0x209def0: False,
            0x209e8b0: False, 0x209e9d0: False, 0x209ffd0: False, 0x20a0054: False, 0x20a07b8: False,
            0x20a0b64: False},
    0x164: {0x20a36c0: False, 0x20a3774: False, 0x20a41cc: False, 0x20a4900: False, 0x20a6efc: False,
            0x20a73fc: False},
    0x168: {0x20a1054: False},
}
SONG_CLOCK = [{pc - (back if usa else 0): judge for back, sites in CLOCK_READS.items() for pc, judge in sites.items()}
              for usa in (False, True)]


def write(path, text):
    data = text.encode()
    if not path.exists() or path.read_bytes() != data:
        path.write_bytes(data)


def regions(rom):
    for header, init in [(32, 0x2167ae0 if rom[15] == ord('E') else 0x2167cc0), (48, 0x238021c)]:
        offset, entry, base, size = struct.unpack_from("<4I", rom, header)
        program = rom[offset:offset+size]
        pos = init - base
        yield base, program[:pos]
        for target, length, bss in struct.iter_unpack("<III", program[-24:]):
            if not (header == 32 and target == 0x27e0000):
                yield target, program[pos:pos+length]
            pos += length
        assert pos == size-24


def number(value):
    return f'{value & 0xffffffff}u'


def signed(n, bits):
    top = 1 << (bits-1)
    return (n ^ top) - top


def reg(n):
    return f'r[{n}]'


def cond(i, body):
    tests = ('c.z','!c.z','c.carry','!c.carry','c.n','!c.n','c.v','!c.v',
             'c.carry&&!c.z','!c.carry||c.z','c.n==c.v','c.n!=c.v',
             '!c.z&&c.n==c.v','c.z||c.n!=c.v')
    return f'if({tests[i]}){{{body}}}' if i < 14 else body


def shift(b, kind, amount, flags=False):
    if type(amount) is int:
        if amount == 0:
            if kind == 0:
                return b
            if kind == 3:
                return f'c.rrx({b},{int(flags)})'
            amount = 32
        if not flags and amount < 32:
            return (f'({b}<<{amount})', f'({b}>>{amount})',
                    f'u32(s32({b})>>{amount})', f'ror({b},{amount})')[kind]
    return f'c.shift({b},{kind},{amount},{int(flags)})'


def alu(kind, a, b, flags):
    if kind in (2,3,4,5,6,7,10,11):
        if kind in (3,7):
            a, b = b, a
        minus = kind in (2,3,6,7,10)
        cin = 'c.carry' if kind in (5,6,7) else str(int(minus))
        if flags:
            return f'c.plus({a},{"~" if minus else ""}{b},{cin})'
        sign = '-' if minus else '+'
        extra = sign + ('!c.carry' if minus else 'c.carry') if kind in (5,6,7) else ''
        return f'({a}{sign}{b}{extra})'
    expr = {0:f'{a}&{b}', 1:f'{a}^{b}', 8:f'{a}&{b}', 9:f'{a}^{b}',
            12:f'{a}|{b}', 13:b, 14:f'{a}&~{b}', 15:f'~{b}'}[kind]
    return f'c.nz({expr})' if flags else expr


def arm(pc, op, usa=False):
    def read(n):
        return reg(n) if n != 15 else number(pc+8)
    def jump(where, exchange=False):
        if exchange:
            return f'c.branch({where});return;'
        return f'c.pc=({where})&~3u;return;'
    def setreg(dest, value):
        return jump(value, True) if dest == 15 else f'r[{dest}]={value};'
    if pc == (0x0202813c - (0x3c if usa else 0)):
        assert op == 0xe92d4008
        return 'extern void samplePen(Task&);samplePen(c);return;'
    if pc == (0x020066cc - (0x38 if usa else 0)):
        assert op == 0xe1832002
        return 'r[2]=((r[2]|r[3])&~4095u)|readPad();'
    judge = SONG_CLOCK[usa].get(pc)
    if judge is not None:
        assert op & 0xfff00fff in (0xe5900020, 0xe5900008)  # clock, music position
        return (f'extern u32 songTime(Task&,u32,bool);'
                f'r[{op>>12&15}]=songTime(c,r[{op>>16&15}]+{op&0xfff}u,{int(judge)});')
    # Sync observes the judge's sweep, press window, matched gem and unmatched strum.
    site = pc + (0x124 if usa else 0)
    if site == 0x209e038:
        assert op == 0xe28d007c
        return 'extern void syncSweep(Task&);syncSweep(c);r[0]=r[13]+124u;'
    if site == 0x209f3c0:
        assert op == 0xe3510000
        return 'extern void syncWindow(Task&);syncWindow(c);c.plus(r[1],~0u,1);'
    if site == 0x209f5cc:
        assert op == 0xe1d300b8
        return 'extern void syncPress(Task&,u32);syncPress(c,r[3]);r[0]=c.get(r[3]+8,2);'
    if site == 0x209f964:
        assert op == 0xe1a0000a
        return 'extern void syncPress(Task&,u32);syncPress(c,0);r[0]=r[10];'
    # Observe the game's result packet before it branches by mode, including wireless.
    if pc == 0x20a39f4 - (0x164 if usa else 0):
        assert op == 0xe5cd0060
        return 'extern void songResult(Task&);songResult(c);c.put(r[13]+96,r[0],1);'
    if pc in (0x209b120 - (0x100 if usa else 0), 0x209f104 - (0x124 if usa else 0)):
        assert op in (0xe5843174,0xe5843170,0xe5c411b4,0xe5c411b0)
        start = (op >> 12 & 15) == 3
        return (f'extern void overdrive(Task&,bool);overdrive(c,{int(start)});'
                f'c.put(r[4]+{op&4095},r[{op>>12&15}],{4 if start else 1});')
    if pc == 0x2098540 - (0x3c if usa else 0):
        assert op == 0xe1a01000
        return 'extern void totalDisplay(Task&);totalDisplay(c);r[1]=r[0];'
    # Match only the known native hook sites. All branch targets use actual ROM addresses.
    adx_pc = pc + (0x1ec if usa else 0)
    if adx_pc in (0x0210d770, 0x0210de04):
        assert op == (0xe0050597 if adx_pc == 0x0210d770 else 0xe1d0a0d0)
        return f'adx(c,{int(adx_pc==0x0210de04)});return;'
    if pc == (0x02012948 - (0x3c if usa else 0)):
        assert op == 0xe92d4ff8
        return 'extern bool songLabel(Task&);if(songLabel(c))return;c.multi(13,0x4ff8,0,1,0,1,0);'
    if pc == (0x02007c6c - (0x3c if usa else 0)):
        assert op == 0xe59f1090
        return 'extern u32 globOffsetCount(Task&);r[1]=globOffsetCount(c);'
    if pc + (0x3c if usa else 0) in (0x0205f988,0x0205fa50,0x0205fac8,0x0205fb40,0x0205fbbc):
        assert op in (0xe92d40f0,0xe92d4030,0xe92d4078)
        return f'extern bool songProgress(Task&);if(songProgress(c))return;c.multi(13,{op&65535},0,1,0,1,0);'
    if pc + (0x1ec if usa else 0) in (0x020cdf2c,0x020d1c70):
        assert op == 0xe5921000
        return 'extern u32 listedSong(Task&);r[1]=listedSong(c);'
    if pc == (0x020ab76c - (0x164 if usa else 0)):
        assert op == 0xe7981001
        return 'extern u32 tourChoice(Task&);r[1]=tourChoice(c);'
    if pc == (0x020ab7cc - (0x164 if usa else 0)):
        assert op == 0xe1d900ba
        return 'extern u32 tourChoices(Task&);r[0]=tourChoices(c);'
    if pc == (0x0205fc54 - (0x3c if usa else 0)):
        assert op == 0xe1a00002
        return 'extern u32 quickplayTotal(Task&);r[0]=quickplayTotal(c);'
    if pc == (0x021370c8 - (0x1ec if usa else 0)):
        assert op == 0xe8b00004
        return 'sendWords(c);return;'
    d, n, m, s = op>>12&15, op>>16&15, op&15, op>>8&15
    a,b = read(n),read(m)
    form = op >> 25 & 7
    p,u,w,l = (bool(op & (1<<i)) for i in (24,23,21,20))
    link = f'r[14]={pc+4}u;'
    illegal = f'c.fail({pc}u);return;'
    if form == 5:
        target = pc+8+signed(op&0xffffff,24)*4
        if op >> 28 == 15:
            return link+jump(number(target+2*p+1),True)
        return (link if p else '')+jump(number(target))
    if op >> 28 == 15:
        return illegal
    if form == 7:
        if p:
            return f'c.bios({op>>16&255});'
        if s == 15:
            key = n*256+m*8+(op>>5&7)
            return setreg(d,f'c.sys[{key}]') if l else f'c.control({key},{read(d)});'
        return illegal
    if form == 6:
        return illegal
    if form == 4:
        mask = op & 65535
        if not mask or n == 15:
            return illegal
        return (f'c.multi({n},{mask},{int(l)},{int(p)},{int(u)},{int(w)},{int(bool(op&0x400000))});'
                + ('return;' if l and mask&0x8000 else ''))
    if op & 0xffffff0 in (0x12fff10,0x12fff30):
        return f'c.branch({b});'+(link if op&32 else '')+'return;'
    if op & 0xfff0ff0 == 0x16f0f10:
        return setreg(d, f'clz32({b})')
    if op & 0xfbf0fff == 0x10f0000:
        return setreg(d,'c.saved()' if op&0x400000 else 'c.status()')
    if op & 0xfb00ff0 == 0x1000090:
        size = 1 if op&0x400000 else 4
        return f'u32 value=c.get({a},{size});c.put({a},{b},{size});'+setreg(d,'value')
    if op & 0xfc000f0 == 0x90:
        expr = f'{b}*{read(s)}' + (f'+{read(d)}' if w else '')
        return setreg(n, f'c.nz({expr})' if l else expr)
    if op & 0xf8000f0 == 0x0800090:
        prod = f'u64(s64(s32({b}))*s32({read(s)}))' if op&0x400000 else f'u64({b})*{read(s)}'
        if w:
            prod += f'+join({read(d)},{a})'
        return f'u64 x={prod};r[{d}]=x;r[{n}]=x>>32;'+('c.nz64(x);' if l else '')
    wide = bool(op & 0x400000)
    if op & 0xf900090 == 0x1000080:
        left = f's16({b}>>{16 if op&32 else 0})'
        right = f's16({read(s)}>>{16 if op&64 else 0})'
        if not wide and w:
            expr = f'u32((s64(s32({b}))*{right})>>16)'
            if not op&32:
                expr += f'+{read(d)}'
        elif wide and not w:
            return f'u64 x=join({read(d)},{a})+s64({left})*{right};r[{d}]=x;r[{n}]=x>>32;'
        else:
            expr = f'u32({left}*{right})'+('' if wide else f'+{read(d)}')
        return setreg(n,expr)
    if op & 0xf9000f0 == 0x1000050:
        return setreg(d,f'c.sat(s64(s32({b})){"-" if w else "+"}c.sat(s64(s32({a}))*{2 if wide else 1}))')
    half = form==0 and op&0x90==0x90
    if form in (2,3) or half:
        if half:
            off = number((op>>4&240)+m) if op&0x400000 else b
            typ = op>>5&3
            if not typ:
                return illegal
            size = (0,2,-1,-2)[typ] if l or typ==1 else 8
            if size==8:
                l = typ==2
                if d>=14:
                    return illegal
        else:
            size = 1 if op&0x400000 else 4
            off = number(op&4095) if form==2 else shift(b,op>>5&3,op>>7&31)
        update = not p or w
        addr = f'{a}{"+" if u else "-"}{off}'
        code = f'u32 at={addr if p else a};'
        if update and n != 15:
            code += f'u32 end={addr};'
        if l:
            code += f'u32 value=c.get(at,{4 if size==8 else size});'
            if size==8:
                code += f'r[{d+1}]=c.get(at+4,4);'
        else:
            code += f'c.put(at,{read(d)},{4 if size==8 else size});'
            if size==8:
                code += f'c.put(at+4,{read(d+1)},4);'
        if update and n != 15:
            code += f'r[{n}]=end;'
        return code + (setreg(d,'value') if l else '')
    kind = op>>21&15
    logical = l and kind in (0,1,8,9,12,13,14,15)
    prefix = ''
    if form == 1:
        rot = s*2
        value = (op&255) * (1<<32|1) >> rot
        b = number(value)
        if logical and rot:
            prefix = f'c.carry={value>>31&1};'
    else:
        b = shift(b,op>>5&3,read(s) if op&16 else op>>7&31,logical)
    if op & 0xdb0f000 == 0x120f000:
        mask = sum(255<<(8*i) for i in range(4) if n>>i&1)
        return f'c.setStatus({b},{mask}u,{int(bool(op&0x400000))});'
    if 8 <= kind <= 11:
        return prefix+alu(kind,a,b,True)+';'
    value = alu(kind,a,b,l and d!=15)
    if d == 15:
        return f'c.restore({value});return;' if l else jump(value)
    return prefix+setreg(d,value)


def thumb(pc, op):
    d,s,t = op&7, op>>3&7, op>>6&7
    rd,rs = reg(d),reg(s)
    i,a = op&255,reg(op>>8&7)
    if op<0x1800:
        return f'{rd}=c.nz({shift(rs,op>>11,op>>6&31,True)});'
    if op<0x2000:
        expr=alu(2 if op&512 else 4,rs,number(t) if op&1024 else reg(t),True)
        return f'{rd}={expr};'
    if op<0x4000:
        kind=(13,10,4,2)[op>>11&3]
        return ('' if kind==10 else a+'=')+alu(kind,a,number(i),True)+';'
    if op<0x4400:
        kind=op>>6&15
        if kind in (2,3,4,7):
            expr='c.nz('+shift(rd,{2:0,3:1,4:2,7:3}[kind],rs,True)+')'
        elif kind==9:
            expr=alu(2,'0u',rs,True)
        elif kind==13:
            expr=f'c.nz({rd}*{rs})'
        else:
            expr=alu(kind,rd,rs,True)
        return ('' if kind in (8,10,11) else rd+'=')+expr+';'
    if op<0x4800:
        dest=reg(d+((op>>4)&8))
        src=reg(op>>3&15)
        return (f'{dest}+={src};',f'c.plus({dest},~{src},1);',
                f'{dest}={src};',f'c.branch({src});return;')[op>>8&3]
    if op<0x5000:
        return f'{a}=c.get({(pc+4 & ~3)+4*i}u,4);'
    if 0x6000<=op<0xa000:
        size=(4,1,2,4)[(op>>12)-6]
        off=(op>>6&31)*size
        if op>=0x9000:
            rd,rs,off=a,'r[13]',i*4
        return f'{rd}=c.get({rs}+{off},{size});' if op&2048 else f'c.put({rs}+{off},{rd},{size});'
    if op>>8==0xb0:
        return f'r[13]{"-" if i&128 else "+"}={(i&127)*4};'
    if op&0xf600==0xb400 or op>>12==12:
        load=int(bool(op&2048))
        sp=op>>12==11
        mask=i+((1<<(14+load)) if sp and op&256 else 0)
        return f'c.multi({13 if sp else op>>8&7},{mask},{load},{int(sp and not load)},{int(not sp or load)},1,0);'+('return;' if mask&32768 else '')
    if op>>8==0xdf:
        return f'c.bios({i});'
    if op>>12==13:
        return cond(op>>8&15,f'c.pc={pc+4+2*signed(i,8)};return;')
    if op>>11==28:
        return f'c.pc={pc+4+2*signed(op&2047,11)};return;'
    return f'c.fail({pc});return;'


def generate(rom, out):
    # Event callback indexing depends on SMULBB. Its opcode differs from
    # SMLAWB by bit 22, not the addressing-mode flag in bit 23.
    assert arm(0x02064128,0xe1610183) == 'r[1]=u32(s16(r[3]>>0)*s16(r[1]>>0));'
    assert arm(0x209ba3c,0xe12fff3e).startswith('c.branch(r[14]);r[14]=')
    islands = [(0x02000000,0x02000800), (0x0212f8c0,0x0212f918),
               (0x02130450,0x02130480), (0x02137438,0x0213744c),
               (0x021376b0,0x02137718), (0x038037b4,0x03803830)]
    usa = rom[15] == ord('E')
    if usa:
        islands = [(a-0x1ec,b-0x1ec) if 0x2100000 <= a < 0x2200000 else (a,b) for a,b in islands]
    pages = {}
    short = []
    for base, data in regions(rom):
        for a,b in islands:
            if base <= a < base+len(data):
                for pc in range(a,b,2):
                    op, = struct.unpack_from("<H",data,pc-base)
                    short.append(f'case {pc}:{{{thumb(pc,op)}}}break;')
        for i, (op,) in enumerate(struct.iter_unpack("<I",data)):
            pc=base+i*4
            pages.setdefault(pc>>8,[]).append((pc,op))
    assert len(short)*2 == sum(b-a for a,b in islands)
    start = '#include "game.h"\n'
    dispatch=[start,'static void compact(Task& c){auto r=c.r;u32 at=c.pc;c.pc+=2;--c.left;switch(at){',*short,'default:c.fail(at);}}']
    body=[start]
    calls=[]
    for index,(page,words) in enumerate(sorted(pages.items())):
        fn=('us' if usa else '')+f'page{page:x}'
        dispatch.append(f'void {fn}(Task&);')
        calls.append(f'case {page}:return {fn}(c);')
        body.append(f'void {fn}(Task& c){{auto r=c.r;switch(c.pc){{')
        for pc,op in words:
            expr=cond(op>>28,arm(pc,op,usa))
            body.append(f'case {pc}:{{if(c.left--<=0){{c.pc={pc};return;}}{expr}}}')
        body.append(f'c.pc={pc+4};return;default:c.fail(c.pc);}}}}')
        if index%48==47 or index+1==len(pages):
            write(out/f'code{index//48:03}.cpp','\n'.join(body))
            body=[start]
    dispatch+=['void nextBlock(Task& c){if(c.thumb)return compact(c);switch(c.pc>>8){',
               *calls,'default:c.fail(c.pc);}}']
    if usa:
        dispatch = [line.replace('void nextBlock(', 'void nextBlockUS(') for line in dispatch]
    write(out/'dispatch.cpp','\n'.join(dispatch))
    write(out/'pages.cmake','set(PAGES\n'+'\n'.join('  "$'+'{BANKS}/code%03d.cpp"'%i for i in range((len(pages)+47)//48))+'\n)\n')
    region = "BLRE" if usa else "BLRP"
    print(f'{len(pages)} {region} code pages and {len(short)} Thumb sites')


if __name__ == '__main__':
    rom, out = map(Path,sys.argv[1:3])
    expected = USA if sys.argv[3:] == ['--usa'] else DIGEST
    with rom.open('rb') as f:
        if hashlib.file_digest(f,'sha256').hexdigest()!=expected:
            raise SystemExit('Expected the original US BLRE image.' if expected == USA else 'Expected the original European BLRP image.')
        f.seek(0)
        code = f.read(0x199400)
    out.mkdir(parents=True, exist_ok=True)
    generate(code,out)

