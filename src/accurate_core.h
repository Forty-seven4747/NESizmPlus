#pragma once

// Cycle-stepped CPU, dot-stepped PPU, frame-accurate APU core used by the Full accuracy setting.
// Standard mode keeps using the instruction-stepped core.

void acc_reset();
unsigned char acc_ram_peek(unsigned short addr);
bool acc_run_frame();

unsigned char acc_palette_entry(int index);
unsigned long long acc_cpu_cycles();
const unsigned char* acc_oam();

// hooks implemented by the platform glue (accurate_glue.cpp) or by the host test harness
unsigned char acc_cart_read(unsigned short addr, unsigned char* driven);
void acc_cart_write(unsigned short addr, unsigned char value);
unsigned char acc_ppu_mem_read(unsigned short addr);
void acc_ppu_mem_write(unsigned short addr, unsigned char value);
void acc_present_line(int y, const unsigned char* pixels);
bool acc_frame_end();
void acc_ctrl_written(unsigned char value);
void acc_mask_written(unsigned char value);
void acc_scanline_clock(int y);
bool acc_cart_irq();
void acc_cart_irq_ack();
void acc_audio_write(unsigned char reg, unsigned char value);
void acc_audio_frame(int half);
unsigned char acc_pad_state(int port);
void acc_palette_sync();
void acc_glue_reset();
