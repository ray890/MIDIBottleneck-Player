// Windows 98 SE fork only: software emulation of the CMOVcc instruction for processors without it (Pentium, Pentium MMX).
//
// Why: the toolchain's pre-built libraries (libstdc++, libmingwex, libgcc) were compiled for the Pentium Pro and later, so they
// contain CMOVcc (about 180 places, e.g. in std::string, operator new and printf). Our own code is compiled for the plain
// Pentium (-march=i586) and has none. On a CPU without CMOV the instruction raises "illegal instruction"; this filter decodes
// it, performs it with the saved registers and flags, and resumes after it. It is slow (one trap per executed CMOV) but
// correct, and it means one program file runs on a Pentium 75 as well as on a Pentium M. It does nothing on a CPU that has CMOV.
// Handled: 0F 40..4F /r with a register or memory source (any ModRM/SIB form), 32-bit operand size. Anything else is passed on.
#include <windows.h>

#include <stdint.h>
#include <string.h>

namespace {

DWORD* register_slot(CONTEXT* c, int index)
{
    switch (index) {
    case 0: return &c->Eax;
    case 1: return &c->Ecx;
    case 2: return &c->Edx;
    case 3: return &c->Ebx;
    case 4: return &c->Esp;
    case 5: return &c->Ebp;
    case 6: return &c->Esi;
    default: return &c->Edi;
    }
}

bool condition_true(int cc, DWORD flags)
{
    const bool cf = (flags & 0x001) != 0, pf = (flags & 0x004) != 0, zf = (flags & 0x040) != 0, sf = (flags & 0x080) != 0, of = (flags & 0x800) != 0;
    bool r = false;
    switch (cc >> 1) {
    case 0: r = of; break;
    case 1: r = cf; break;
    case 2: r = zf; break;
    case 3: r = cf || zf; break;
    case 4: r = sf; break;
    case 5: r = pf; break;
    case 6: r = sf != of; break;
    default: r = zf || (sf != of); break;
    }
    return (cc & 1) ? !r : r;
}

} // namespace

// Decodes and performs the CMOVcc at c->Eip. Returns false when the bytes at Eip are not a CMOVcc this function handles.
extern "C" bool w98_emulate_cmov(CONTEXT* c)
{
    const uint8_t* ip = reinterpret_cast<const uint8_t*>(c->Eip);
    if (ip[0] != 0x0F || (ip[1] & 0xF0) != 0x40) return false;
    const int cc = ip[1] & 0x0F;
    const uint8_t modrm = ip[2];
    const int mod = modrm >> 6, reg = (modrm >> 3) & 7, rm = modrm & 7;
    size_t length = 3;
    DWORD source = 0;
    bool condition = condition_true(cc, c->EFlags);
    if (mod == 3) {
        source = *register_slot(c, rm);
    } else {
        uint32_t address = 0;
        if (rm == 4) {
            const uint8_t sib = ip[length++];
            const int scale = sib >> 6, index = (sib >> 3) & 7, base = sib & 7;
            if (index != 4) address += *register_slot(c, index) << scale;
            if (base == 5 && mod == 0) { int32_t d; memcpy(&d, ip + length, 4); address += static_cast<uint32_t>(d); length += 4; }
            else address += *register_slot(c, base);
        } else if (rm == 5 && mod == 0) {
            int32_t d;
            memcpy(&d, ip + length, 4);
            address = static_cast<uint32_t>(d);
            length += 4;
        } else {
            address = *register_slot(c, rm);
        }
        if (mod == 1) { address += static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(ip[length]))); length += 1; }
        else if (mod == 2) { int32_t d; memcpy(&d, ip + length, 4); address += static_cast<uint32_t>(d); length += 4; }
        if (condition) memcpy(&source, reinterpret_cast<const void*>(address), 4);   // a real CMOV also reads on a false condition; not needed here
    }
    if (condition) *register_slot(c, reg) = source;
    c->Eip += static_cast<DWORD>(length);
    return true;
}

namespace {

LONG WINAPI cmov_filter(EXCEPTION_POINTERS* info)
{
    if (info->ExceptionRecord->ExceptionCode == EXCEPTION_ILLEGAL_INSTRUCTION && w98_emulate_cmov(info->ContextRecord))
        return EXCEPTION_CONTINUE_EXECUTION;
    return EXCEPTION_CONTINUE_SEARCH;
}

} // namespace

extern "C" void w98_install_cmov_emulation() { SetUnhandledExceptionFilter(cmov_filter); }

// ---- self-test: the emulation against the processor's own CMOVcc (run on a PC that has it) ----
namespace {

#define W98_NATIVE_CASE(n, mnemonic) \
    case n: __asm__ volatile("pushl %[f]\n\tpopfl\n\t" mnemonic " %[s], %[d]" : [d] "+r"(dst) : [s] "r"(src), [f] "r"(flags) : "cc"); break;

uint32_t native_cmov(int cc, uint32_t flags, uint32_t dst, uint32_t src)
{
    switch (cc) {
        W98_NATIVE_CASE(0, "cmovo") W98_NATIVE_CASE(1, "cmovno") W98_NATIVE_CASE(2, "cmovb") W98_NATIVE_CASE(3, "cmovae")
        W98_NATIVE_CASE(4, "cmove") W98_NATIVE_CASE(5, "cmovne") W98_NATIVE_CASE(6, "cmovbe") W98_NATIVE_CASE(7, "cmova")
        W98_NATIVE_CASE(8, "cmovs") W98_NATIVE_CASE(9, "cmovns") W98_NATIVE_CASE(10, "cmovp") W98_NATIVE_CASE(11, "cmovnp")
        W98_NATIVE_CASE(12, "cmovl") W98_NATIVE_CASE(13, "cmovge") W98_NATIVE_CASE(14, "cmovle") W98_NATIVE_CASE(15, "cmovg")
    }
    return dst;
}

struct Case {
    uint8_t code[16];
    size_t length;
    int reg_index;      // which register receives the result (CONTEXT slot index)
    uint32_t initial;   // its starting value
    uint32_t source;    // what the native instruction reads
};

} // namespace

// Returns the number of failed cases (0 = the emulation agrees with the processor).
extern "C" int w98_cmov_selftest(int* casesRun)
{
    int failures = 0, cases = 0;
    uint32_t memory[8] = { 0x11111111, 0x22222222, 0x33333333, 0x44444444, 0x55555555, 0x66666666, 0x77777777, 0x88888888 };
    const uint32_t flagSets[] = { 0x2, 0x3, 0x6, 0x46, 0x86, 0x886, 0x802, 0x84, 0x44, 0x7, 0x887, 0x0C5 };
    for (int cc = 0; cc < 16; ++cc) {
        for (size_t fi = 0; fi < sizeof flagSets / sizeof flagSets[0]; ++fi) {
            const uint32_t flags = flagSets[fi] | 0x2;
            const uint8_t op = static_cast<uint8_t>(0x40 + cc);
            for (int form = 0; form < 4; ++form) {
                CONTEXT c;
                memset(&c, 0, sizeof c);
                uint8_t code[16] = { 0x0F, op };
                size_t length = 0;
                uint32_t initial = 0xAAAA0000u + static_cast<uint32_t>(form), source = 0;
                DWORD* result = nullptr;
                c.EFlags = flags;
                c.Eax = initial; c.Ecx = 0xBBBB0002; c.Edx = initial; c.Esi = 0; c.Edi = initial;
                c.Ebx = reinterpret_cast<DWORD>(&memory[0]);
                if (form == 0) { code[2] = 0xC1; length = 3; source = c.Ecx; result = &c.Eax; }                       // cmovCC eax, ecx
                else if (form == 1) { code[2] = 0x54; code[3] = 0xB3; code[4] = 0x04; length = 5; source = memory[1]; result = &c.Edx; }   // edx, [ebx+esi*4+4]
                else if (form == 2) {                                                                                   // edi, [disp32]
                    code[2] = 0x3D; const uint32_t a = reinterpret_cast<uint32_t>(&memory[5]); memcpy(code + 3, &a, 4); length = 7; source = memory[5]; result = &c.Edi;
                } else { code[2] = 0x75; code[3] = 0xF8; length = 4; c.Ebp = reinterpret_cast<DWORD>(&memory[4]) + 8; c.Esi = initial; source = memory[4]; result = &c.Esi; }   // esi, [ebp-8]
                c.Eip = reinterpret_cast<DWORD>(code);
                const bool handled = w98_emulate_cmov(&c);
                const uint32_t expected = native_cmov(cc, flags, initial, source);
                ++cases;
                if (!handled || *result != expected || c.Eip != reinterpret_cast<DWORD>(code) + length) ++failures;
            }
        }
    }
    if (casesRun) *casesRun = cases;
    return failures;
}
