// fm_bank_file.h (project decision): reads an FM instrument bank from memory: OP2 (Doom), WOPL, OPLI, TMB, IBK, SBI, BNK, DX7 SYX,
// Miles AD / OPL.
// Any thread; no engine call. Every length is checked: a damaged, cut or foreign file gives a plain message, never a read past the end.
// The formats, their sources and what is lost: the comments at each reader in the .cpp.
#pragma once
#include "fm_bank_tables.h"
#include <cstddef>
#include <string>
#include <vector>

namespace midibn {

const size_t kFmBankFileMax = 16u * 1024u * 1024u;   // a larger file is refused; the caller need not read more than this + 1 bytes

enum class FmBankKind { None, Op2, Wopl, Opli, Tmb, Ibk, Sbi, Bnk, Dx7, Miles };

struct FmBankFile {
    FmBankKind kind = FmBankKind::None;
    std::string format;                // for the user: "Doom OP2 bank"
    fm_bank_tables_t tables;           // OPL sounds; empty for DX7
    std::vector<uint8_t> dx7;          // DX7 voices, 128 bytes each (the DX7's packed layout), at most 128 of them
    std::vector<std::string> notes;    // for the user: what the file lacks and what cannot be played exactly as written
    FmBankFile();
};

// false = refused: `error` is one plain sentence for the user and `out` is left as it was.
// name_hint: the file's name (only its ending is used, for TMB, AD and OPL, which have no mark of their own); may be empty.
bool fm_bank_file_read(const uint8_t* data, size_t size, const std::string& name_hint, FmBankFile& out, std::string& error);

}   // namespace midibn
