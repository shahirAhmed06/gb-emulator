#pragma once
#include "types.h"
#include <string>

class GB;

// Disassemble the instruction at addr (reads via GB::debug_read).
// Returns the instruction length in bytes (1-3).
int disasm(GB& gb, u16 addr, std::string& out);
