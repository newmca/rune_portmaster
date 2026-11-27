# Clears the FUNC_DESCR_SYNCHRONOUS bit on eh_se_translate's FuncInfo so the
# test DLL matches what an /EHa compiler emits for a function that installs an
# SE translator. clang 14 cannot emit async FuncInfo itself, and under /EHs it
# would not even consult the translator, so this test-only patch flips the one
# flag. The compiled function body is identical either way. (-I: run isolated.)
import struct, sys

path = sys.argv[1]
d = bytearray(open(path, "rb").read())
e = struct.unpack_from("<I", d, 0x3c)[0]
nsec = struct.unpack_from("<H", d, e + 6)[0]
opt = struct.unpack_from("<H", d, e + 20)[0]
imgbase = struct.unpack_from("<I", d, e + 24 + 28)[0]
expdir_rva = struct.unpack_from("<I", d, e + 24 + 96)[0]
so = e + 24 + opt
secs = []
for i in range(nsec):
    o = so + i * 40
    vs, va, rs, ro = struct.unpack_from("<IIII", d, o + 8)
    secs.append((va, vs, ro, rs))

def off(va):
    for va0, vs, ro, rs in secs:
        if va0 <= va < va0 + max(vs, rs):
            return ro + (va - va0)
    return None

# Find eh_se_translate's RVA in the export table.
eo = off(expdir_rva)
nfun, nname = struct.unpack_from("<II", d, eo + 20)
ao, no, oo = (off(x) for x in struct.unpack_from("<III", d, eo + 28))
target = None
for i in range(nname):
    nameptr = struct.unpack_from("<I", d, no + i * 4)[0]
    s = off(nameptr)
    nm = d[s:d.index(b"\0", s)].decode()
    if nm == "eh_se_translate":
        ordi = struct.unpack_from("<H", d, oo + i * 2)[0]
        target = struct.unpack_from("<I", d, ao + ordi * 4)[0]
if target is None:
    sys.exit("eh_se_translate not found")

# The prolog stores the per-function handler thunk address into the EH
# registration: "mov dword [ebp-0x14], <thunk>" (c7 45 ec <imm32>). The thunk
# is "mov eax, <FuncInfo> ; jmp __CxxFrameHandler3" (b8 <imm32> e9 ...).
blob = d[off(target):off(target) + 160]
fioff = None
i = 0
while True:
    i = blob.find(bytes([0xc7, 0x45, 0xec]), i)
    if i < 0:
        break
    thunk = struct.unpack_from("<I", blob, i + 3)[0]
    to = off(thunk - imgbase)
    if to is not None and d[to] == 0xb8:                 # mov eax, imm32
        fi = struct.unpack_from("<I", d, to + 1)[0]
        co = off(fi - imgbase)
        if co is not None and struct.unpack_from("<I", d, co)[0] in (0x19930521, 0x19930522):
            fioff = co
            break
    i += 1
if fioff is None:
    sys.exit("FuncInfo not found via eh_se_translate's handler thunk")

flags_off = fioff + 32
old = struct.unpack_from("<I", d, flags_off)[0]
struct.pack_into("<I", d, flags_off, old & ~1)           # clear FUNC_DESCR_SYNCHRONOUS
open(path, "wb").write(d)
print("patched eh_se_translate FuncInfo flags %08x -> %08x" % (old, old & ~1))
