#pragma once
#include <cstdint>
namespace bothy::hal::keymap {
inline constexpr int kRows = 4;   // LilyGO keypad.ino KEYPAD_ROWS
inline constexpr int kCols = 10;  // LilyGO keypad.ino KEYPAD_COLS

// Special keys (LilyGO keypad.ino uses its own KEY_* codes; these are Bothy's internal markers).
inline constexpr char kNone = 0, kDel = 1, kEnt = 2, kAlt = 3, kSym = 4, kUp = 5, kMic = 6, kSpk = 7;

// keypad.ino keymap_lower / keymap_upper / keymap_sym, same positions.
inline constexpr char kLower[kRows][kCols] = {
    {'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p'},
    {'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', kDel},
    {kAlt, 'z', 'x', 'c', 'v', 'b', 'n', 'm', '$', kEnt},
    {kNone, kNone, kNone, kNone, kNone, kUp, kMic, ' ', kSym, kUp},
};
inline constexpr char kUpper[kRows][kCols] = {
    {'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P'},
    {'A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L', kDel},
    {kAlt, 'Z', 'X', 'C', 'V', 'B', 'N', 'M', '$', kEnt},
    {kNone, kNone, kNone, kNone, kNone, kUp, kMic, ' ', kSym, kUp},
};
inline constexpr char kSymbols[kRows][kCols] = {
    {'#', '1', '2', '3', '(', ')', '_', '-', '+', '@'},
    {'*', '4', '5', '6', '/', ':', ';', '\'', '"', kDel},
    {kAlt, '7', '8', '9', '?', '!', ',', '.', kSpk, kEnt},
    {kNone, kNone, kNone, kNone, kNone, kUp, '0', ' ', kSym, kUp},
};


// TCA8418 FIFO event: bit 7 is press, bits 0..6 one-based matrix
// index with reversed columns. Portable decoder used by hardware & tests.
// The vendor sample reverses the logical modifier functions. Preserve the
// physical matrix (LilyGO T-Deck-MAX examples/keypad/keypad.ino) but assign
// Shift to case and SYM/Alt to the printed secondary legends. A tap latches
// one character; holding either modifier applies it to every key until release.
class Decoder {
    uint16_t shift_columns_=0;
    bool sym_held_=false, alt_held_=false, shift_once_=false, sym_once_=false;
    bool shift_used_=false, sym_used_=false;
    uint32_t held_=0;
public:
    uint32_t heldMask() const { return held_; }
    char feed(uint8_t event) {
        const bool pressed=(event & 0x80)!=0;
        const int index=int(event & 0x7f)-1;
        if(index<0 || index>=kRows*kCols) return kNone;
        const int row=index/kCols, col=kCols-1-index%kCols;
        const char base=kLower[row][col];
        if(base>='a'&&base<='z'){const uint32_t bit=1u<<(base-'a');if(pressed)held_|=bit;else held_&=~bit;}
        if(base==kNone) return kNone;
        if(base==kUp) {
            const uint16_t bit=uint16_t(1u<<col);
            if(pressed){if(!shift_columns_){shift_used_=false;shift_once_=false;}shift_columns_|=bit;}
            else if(shift_columns_&bit){shift_columns_&=uint16_t(~bit);if(!shift_columns_&&!shift_used_)shift_once_=true;}
            return kNone;
        }
        if(base==kSym||base==kAlt){
            bool& held=base==kSym?sym_held_:alt_held_;
            if(pressed){if(!sym_held_&&!alt_held_){sym_used_=false;sym_once_=false;}held=true;}
            else if(held){held=false;if(!sym_held_&&!alt_held_&&!sym_used_)sym_once_=true;}
            return kNone;
        }
        if(!pressed)return kNone;
        const bool symbols=sym_held_||alt_held_||sym_once_;
        const bool upper=shift_columns_||shift_once_;
        const char c=(symbols||(upper&&base==kMic))?kSymbols[row][col]:upper?kUpper[row][col]:base;
        shift_used_=shift_columns_!=0; sym_used_=sym_held_||alt_held_;
        shift_once_=sym_once_=false;
        return c==kSpk?kNone:c;
    }
};
}
