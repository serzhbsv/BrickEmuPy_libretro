// SPLB20Core.cpp
#include "SPLB20Core.h"
#include <cstring>
#include <algorithm>

// Логирование: Android — через logcat, везде остальное — через stderr.
// Благодаря этому ядро собирается и как libretro-модуль, и без изменений.
#ifdef __ANDROID__
#include <android/log.h>
#define LOG_TAG "SPLB20Core"
#define LOGD(...) __android_log_print(ANDROID_LOG_DEBUG, LOG_TAG, __VA_ARGS__)
#else
#include <cstdio>
#define LOGD(...) do { std::fprintf(stderr, "[SPLB20Core] "); \
                       std::fprintf(stderr, __VA_ARGS__); \
                       std::fprintf(stderr, "\n"); } while (0)
#endif

// Константы из Python-кода
const uint32_t ADDRESS_SPACE_SIZE = 0x10000;
const uint16_t SFR_OFFSET = 0x40;
const uint16_t SFR_SIZE = 0x40;
const uint16_t CPU_RAM_OFFSET = 0x80;
const uint16_t CPURAM_SIZE = 0x80;
const uint16_t DATARAM_OFFSET = 0x200;
const uint16_t DATARAM_SIZE = 0x800;
const uint16_t LCDRAM_OFFSET = 0x00;
const uint16_t LCDRAM_SIZE = 0x40;

const uint16_t VADDR_NMI = 0xFFFA;
const uint16_t VADDR_RESET = 0xFFFC;
const uint16_t VADDR_IRQ = 0xFFFE;

const uint8_t IO_INT_CFG_T2HZ_INT = 0x01;
const uint8_t IO_INT_CFG_T128HZ_INT = 0x02;
const uint8_t IO_INT_CFG_POWERKEY_INT = 0x04;
const uint8_t IO_INT_CFG_NORMALKEY_INT = 0x08;
const uint8_t IO_INT_CFG_COUNTER_INT = 0x10;
const uint8_t IO_INT_CFG_NMI_ENBL = 0x80;

const uint8_t IO_SYS_CTRL_STATUS = 0x03;
const uint8_t IO_SYS_CTRL_LCD_ENBL = 0x04;
const uint8_t IO_SYS_CTRL_LCD_ON = 0x08;
const uint8_t IO_SYS_CTRL_TIMER_ENBL = 0x10;
const uint8_t IO_SYS_CTRL_32K_ENBL = 0x20;
const uint8_t IO_SYS_CTRL_CPU_STOP = 0x40;
const uint8_t IO_SYS_CTRL_ROSC_STOP = 0x80;
static constexpr float MAIN_CLOCK = 360000.0f;   // из Apollo2in1.brick: "clock": 360000

// ============================================================
// КОНСТРУКТОР И ИНИЦИАЛИЗАЦИЯ
// ============================================================
SPLB20Core::SPLB20Core(const std::vector<uint8_t>& romData, int clock, bool nonCrystal)
    : ROM(romData), clockSpeed(clock), nonCrystalMode(nonCrystal) {

    // Инициализация памяти
    RAM.fill(0);
    DATA_RAM.fill(0);
    LCD_RAM.fill(0);

    // Настройка таймеров
    subClockDiv = static_cast<float>(clock) / 32768.0f;

    // Заполняем таблицу инструкций
    initExecuteTable();

    // Сброс
    reset();
}

SPLB20Core::~SPLB20Core() {
    // Ничего особенного
}

void SPLB20Core::initExecuteTable() {
    // Заполняем все заглушками
    executeTable.fill(&SPLB20Core::op_dummy);

    // ---- ГРУППА 0x00-0x0F ----
    executeTable[0x00] = &SPLB20Core::op_brk;
    executeTable[0x05] = &SPLB20Core::op_ora_zp;
    executeTable[0x08] = &SPLB20Core::op_php;
    executeTable[0x09] = &SPLB20Core::op_ora_imm;
    executeTable[0x10] = &SPLB20Core::op_bpl;
    executeTable[0x18] = &SPLB20Core::op_clc;
    executeTable[0x20] = &SPLB20Core::op_jsr_abs;
    executeTable[0x24] = &SPLB20Core::op_bit_zp;
    executeTable[0x25] = &SPLB20Core::op_and_zp;
    executeTable[0x26] = &SPLB20Core::op_rol_zp;
    executeTable[0x28] = &SPLB20Core::op_plp;
    executeTable[0x29] = &SPLB20Core::op_and_imm;
    executeTable[0x2A] = &SPLB20Core::op_rol_a;
    executeTable[0x2C] = &SPLB20Core::op_bit_abs;
    executeTable[0x30] = &SPLB20Core::op_bmi;
    executeTable[0x38] = &SPLB20Core::op_sec;

    // ---- ГРУППА 0x40-0x4F ----
    executeTable[0x40] = &SPLB20Core::op_rti;
    executeTable[0x45] = &SPLB20Core::op_eor_zp;
    executeTable[0x48] = &SPLB20Core::op_pha;
    executeTable[0x49] = &SPLB20Core::op_eor_imm;
    executeTable[0x4C] = &SPLB20Core::op_jmp_abs;
    executeTable[0x50] = &SPLB20Core::op_bvc;
    executeTable[0x55] = &SPLB20Core::op_eor_zp_x;
    executeTable[0x58] = &SPLB20Core::op_cli;
    executeTable[0x60] = &SPLB20Core::op_rts;
    executeTable[0x65] = &SPLB20Core::op_adc_zp;
    executeTable[0x66] = &SPLB20Core::op_ror_zp;
    executeTable[0x68] = &SPLB20Core::op_pla;
    executeTable[0x69] = &SPLB20Core::op_adc_imm;
    executeTable[0x6A] = &SPLB20Core::op_ror_a;
    executeTable[0x6C] = &SPLB20Core::op_jmp_ind;
    executeTable[0x70] = &SPLB20Core::op_bvs;
    executeTable[0x78] = &SPLB20Core::op_sei;

    // ---- ГРУППА 0x80-0x8F ----
    executeTable[0x81] = &SPLB20Core::op_sta_ind_x;
    executeTable[0x85] = &SPLB20Core::op_sta_zp;
    executeTable[0x86] = &SPLB20Core::op_stx_zp;
    executeTable[0x8A] = &SPLB20Core::op_txa;
    executeTable[0x8E] = &SPLB20Core::op_stx_abs;
    executeTable[0x90] = &SPLB20Core::op_bcc;
    executeTable[0x95] = &SPLB20Core::op_sta_zp_x;
    executeTable[0x9A] = &SPLB20Core::op_txs;
    executeTable[0xA1] = &SPLB20Core::op_lda_ind_x;
    executeTable[0xA2] = &SPLB20Core::op_ldx_imm;
    executeTable[0xA5] = &SPLB20Core::op_lda_zp;
    executeTable[0xA6] = &SPLB20Core::op_ldx_zp;
    executeTable[0xA9] = &SPLB20Core::op_lda_imm;
    executeTable[0xAA] = &SPLB20Core::op_tax;
    executeTable[0xAD] = &SPLB20Core::op_lda_abs;
    executeTable[0xAE] = &SPLB20Core::op_ldx_abs;
    executeTable[0xB0] = &SPLB20Core::op_bcs;
    executeTable[0xB5] = &SPLB20Core::op_lda_zp_x;
    executeTable[0xB8] = &SPLB20Core::op_clv;
    executeTable[0xBA] = &SPLB20Core::op_tsx;
    executeTable[0xBD] = &SPLB20Core::op_lda_abs_x;

    // ---- ГРУППА 0xC0-0xFF ----
    executeTable[0xC0] = &SPLB20Core::op_cpx_imm;
    executeTable[0xC4] = &SPLB20Core::op_cpx_zp;
    executeTable[0xC5] = &SPLB20Core::op_cmp_zp;
    executeTable[0xC6] = &SPLB20Core::op_dec_zp;
    executeTable[0xC9] = &SPLB20Core::op_cmp_imm;
    executeTable[0xCA] = &SPLB20Core::op_dex;
    executeTable[0xD0] = &SPLB20Core::op_bne;
    executeTable[0xD5] = &SPLB20Core::op_cmp_zp_x;
    executeTable[0xD6] = &SPLB20Core::op_dec_zp_x;
    executeTable[0xE0] = &SPLB20Core::op_cpx_imm; // Дубликат (как в Python)
    executeTable[0xE4] = &SPLB20Core::op_cpx_zp;   // Дубликат (как в Python)
    executeTable[0xE5] = &SPLB20Core::op_sbc_zp;
    executeTable[0xE6] = &SPLB20Core::op_inc_zp;
    executeTable[0xE8] = &SPLB20Core::op_inx;
    executeTable[0xE9] = &SPLB20Core::op_sbc_imm;
    executeTable[0xEA] = &SPLB20Core::op_nop;
    executeTable[0xF0] = &SPLB20Core::op_beq;
    executeTable[0xF8] = &SPLB20Core::op_sed;
}

// ============================================================
// СБРОС
// ============================================================

void SPLB20Core::reset() {
    timerCounter = 0;
    T2HZCounter = 0;
    T128HZCounter = 0;

    PC = 0;
    SP = 0;
    A = 0;
    X = 0;
    Y = 0;

    setPS(0x04);

    ROSC_ENBL = true;
    CPU_ENBL = true;

    RAM.fill(0);
    DATA_RAM.fill(0);
    LCD_RAM.fill(0);

    PDIR_PA = 0;
    PCFG_PA = 0;
    PLATCH_PA = 0;
    PULLUP_PA = 0;
    portAInput = 0;
    portInput[0] = 0;
    portInput[1] = 0;
    LCD_CFG = 0;
    LCD_BIAS = 0;
    SYS_CTRL = 0;
    INT_CFG = 0;
    IREQ = 0;

    TC_PRESET = 0;
	TC = 0;
	soundEnable = false;
    PRESCALAR = 0;
    KEYSCAN_CTRL = 0;
    pullupExt = 0x3F;   // port_pullup.PA из .brick

    goVector(VADDR_RESET);
}

// ============================================================
// ВСПОМОГАТЕЛЬНЫЕ МЕТОДЫ
// ============================================================

uint8_t SPLB20Core::readMem(uint16_t addr) {
    if (addr >= LCDRAM_OFFSET && addr < LCDRAM_OFFSET + LCDRAM_SIZE) {
        return LCD_RAM[addr - LCDRAM_OFFSET];
    }
    else if (addr >= CPU_RAM_OFFSET && addr < CPU_RAM_OFFSET + CPURAM_SIZE) {
        return RAM[addr - CPU_RAM_OFFSET];
    }
    else if (addr >= DATARAM_OFFSET && (addr & 0x8FFF) < DATARAM_SIZE) {
        return DATA_RAM[addr & 0xFFF];
    }
    else if (addr >= SFR_OFFSET && addr < SFR_OFFSET + SFR_SIZE) {
        switch (addr) {
            case 0x70: return LCD_CFG;
            case 0x71: return PDIR_PA;
            case 0x72: return PCFG_PA;
            case 0x73: return portReadPA();
            case 0x76: return LCD_BIAS;
            case 0x79: return IREQ | (INT_CFG & 0x80);
            case 0x7A: return SYS_CTRL;
            case 0x7B: return TC_PRESET;
            case 0x7C: return PRESCALAR;
            case 0x7E: return KEYSCAN_CTRL;
            default: return 0;
        }
    }
    else if (addr >= ADDRESS_SPACE_SIZE - ROM.size()) {
        return ROM[addr - (ADDRESS_SPACE_SIZE - ROM.size())];
    }
    return 0;
}

void SPLB20Core::writeMem(uint16_t addr, uint8_t value) {
    if (addr >= LCDRAM_OFFSET && addr < LCDRAM_OFFSET + LCDRAM_SIZE) {
        LCD_RAM[addr - LCDRAM_OFFSET] = value;
    }
    else if (addr >= CPU_RAM_OFFSET && addr < CPU_RAM_OFFSET + CPURAM_SIZE) {
        RAM[addr - CPU_RAM_OFFSET] = value;
    }
    else if (addr >= DATARAM_OFFSET && (addr & 0x8FFF) < DATARAM_SIZE) {
        DATA_RAM[addr & 0xFFF] = value;
    }
    else if (addr >= SFR_OFFSET && addr < SFR_OFFSET + SFR_SIZE) {
        switch (addr) {
            case 0x70: LCD_CFG = value; break;
            case 0x71: PDIR_PA = value; break;
            case 0x72:
                PCFG_PA = value;
                setSoundEnable((value & 0xC0) == 0xC0);   // пьезо включают портами A
                break;
            case 0x73: PLATCH_PA = value; break;
            case 0x76: LCD_BIAS = value; break;
            case 0x79: INT_CFG = value; break;
            case 0x7A: {
                ROSC_ENBL = ((SYS_CTRL | ~value) & IO_SYS_CTRL_ROSC_STOP) > 0;
                CPU_ENBL  = ((SYS_CTRL | ~value) & IO_SYS_CTRL_CPU_STOP)  > 0;
                SYS_CTRL = value;
                if ((!ROSC_ENBL && nonCrystalMode) || !(value & IO_SYS_CTRL_TIMER_ENBL))
                    setSoundEnable(false);
                else
                    setSoundEnable((PCFG_PA & 0xC0) == 0xC0);
                break;
            }
            case 0x7B: TC_PRESET = value; break;
            case 0x7C: PRESCALAR = value; break;
            case 0x7E: KEYSCAN_CTRL = value; break;
            default: break;
        }
    }
}

// --- порт A: входы ---

uint8_t SPLB20Core::portReadPA() const {


    return (uint8_t)((~PDIR_PA & PLATCH_PA) |
        (PDIR_PA & (~portInput[0] &
        (portInput[1] | PULLUP_PA | pullupExt))));
}

void SPLB20Core::pinHandler(uint8_t mask, int level) {
    uint8_t prev = portReadPA();
    portInput[0] &= ~mask;
    portInput[1] &= ~mask;
    if (level >= 0)
        portInput[level] |= mask;

    bool changed = (prev != portReadPA());
    if (changed && level == 0) {                 // фронт нажатия
        if (INT_CFG & IO_INT_CFG_NORMALKEY_INT) {
            IREQ |= IO_INT_CFG_NORMALKEY_INT;
            NMI();
        }
        if (mask & 0x01) {
            if (INT_CFG & IO_INT_CFG_POWERKEY_INT) {
                IREQ |= IO_INT_CFG_POWERKEY_INT;
                NMI();
            }
        }
    }

/*    FILE* f = fopen("pins.log", "a");            // временно, убрать после отладки
    if (f) {
        fprintf(f, "[pins] mask=%02X lvl=%d changed=%d cfg=%02X irq=%02X\n",
                mask, level, (int)changed, INT_CFG, IREQ);
        fclose(f);
    }
	*/
}


void SPLB20Core::NMI() {
    if (!(INT_CFG & IO_INT_CFG_NMI_ENBL))
        return;

    if (ROSC_ENBL && CPU_ENBL) {
        // обычный NMI: пуш PC, PS, прыжок на 0xFFFA
        writeMem(SP, PC >> 8); SP = (SP - 1) & 0xFF;
        writeMem(SP, PC & 0xFF); SP = (SP - 1) & 0xFF;
        writeMem(SP, ps());      SP = (SP - 1) & 0xFF;
        goVector(VADDR_NMI);
        SYS_CTRL &= ~0x3;
    } else {
        // пробуждение из сна
        if (SYS_CTRL & IO_SYS_CTRL_32K_ENBL)
            SYS_CTRL |= 0x1;
        else
            SYS_CTRL |= 0x3;
        CPU_ENBL = ROSC_ENBL = 1;
        INT_CFG &= ~IO_INT_CFG_NMI_ENBL;
        goVector(VADDR_RESET);
    }
}




// Пьезо питается от таймера (см. SPLB20Sound.py):
// freq = clockSpeed / (1 << PRESCALAR) / (TC_PRESET + 1)
// Пьезо питается от таймера (см. SPLB20Sound.py):
// freq = clockSpeed / (1 << PRESCALAR) / (TC_PRESET + 1)
float SPLB20Core::buzzerFrequency() const {
    if (!soundEnable) return 0.0f;
    if (!(SYS_CTRL & IO_SYS_CTRL_TIMER_ENBL)) return 0.0f;
    if (TC_PRESET == 0) return 0.0f;

    float freq = (float)MAIN_CLOCK / (1 << (PRESCALAR & 0x1F)) / (TC_PRESET + 1);

    return (freq >= 20.0f && freq <= 25000.0f) ? freq : 0.0f;
}




void SPLB20Core::goVector(uint16_t addr) {
    PC = ROM[(addr - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()] |
         (ROM[(addr + 1 - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()] << 8);
}

void SPLB20Core::timersClock(int execCycles) {
    // Таймер
    if (SYS_CTRL & IO_SYS_CTRL_TIMER_ENBL) {
        timerCounter -= execCycles;
        while (timerCounter <= 0) {
            timerCounter += (1 << PRESCALAR);
            TC--;
            if (TC < 0) {
                TC = TC_PRESET;                    // перезагрузка счётчика из предустановки
                if (INT_CFG & IO_INT_CFG_COUNTER_INT) {
                    IREQ |= IO_INT_CFG_COUNTER_INT;
                    NMI();
                }
            }
        }
    }


    // T2HZ
    T2HZCounter -= execCycles;
    while (T2HZCounter <= 0) {
        if (nonCrystalMode) {
            T2HZCounter += (1 << PRESCALAR) * (32768 / 2);
        } else {
            T2HZCounter += subClockDiv * (32768 / 2);
        }
        if (INT_CFG & IO_INT_CFG_T2HZ_INT) {
            IREQ |= IO_INT_CFG_T2HZ_INT;
            NMI();
        }
    }

    // T128HZ
    T128HZCounter -= execCycles;
    while (T128HZCounter <= 0) {
        if (nonCrystalMode) {
            T128HZCounter += (1 << PRESCALAR) * (32768 / 128);
        } else {
            T128HZCounter += subClockDiv * (32768 / 128);
        }
        if (INT_CFG & IO_INT_CFG_T128HZ_INT) {
            IREQ |= IO_INT_CFG_T128HZ_INT;
            NMI();
        }
    }
}

void SPLB20Core::IRQ() {
    writeMem(SP, (PC >> 8) & 0xFF);
    SP = (SP - 1) & 0xFF;
    writeMem(SP, PC & 0xFF);
    SP = (SP - 1) & 0xFF;
    writeMem(SP, ps());
    SP = (SP - 1) & 0xFF;
    IF = 1;
    goVector(VADDR_IRQ);
}

uint8_t SPLB20Core::ps() const {
    return (NF << 7) | (VF << 6) | (BF << 4) | (DF << 3) | (IF << 2) | (ZF << 1) | CF;
}

void SPLB20Core::setPS(uint8_t ps) {
    NF = (ps >> 7) & 0x1;
    VF = (ps & 0x40) ? 1 : 0;
    BF = (ps & 0x10) ? 1 : 0;
    DF = (ps & 0x08) ? 1 : 0;
    IF = (ps & 0x04) ? 1 : 0;
    ZF = (ps & 0x02) ? 1 : 0;
    CF = ps & 0x1;
}

void SPLB20Core::adc(uint8_t operand) {
    uint16_t result = A + operand + CF;
    VF = ((~(A ^ operand) & (A ^ result)) >> 7) & 0x1;
    NF = (result >> 7) & 0x1;
    ZF = ((result & 0xFF) == 0);
    CF = (result > 0xFF) ? 1 : 0;
    A = result & 0xFF;
}

void SPLB20Core::sbc(uint8_t operand) {
    uint16_t result = A - operand - (CF ^ 1);
    VF = (((A ^ operand) & (A ^ result)) >> 7) & 0x1;
    NF = (result >> 7) & 0x1;
    ZF = ((result & 0xFF) == 0);
    CF = (result >= 0) ? 1 : 0;
    A = result & 0xFF;
}

// ============================================================
// ГЛАВНЫЙ ЦИКЛ
// ============================================================

int SPLB20Core::clock() {
    if (!ROSC_ENBL || !CPU_ENBL) {
        // CPU усыпан (sleep). Пока жив хоть один генератор (ROSC или кварц
        // 32 кГц), медленные таймеры продолжают тикать, и их прерывания
        // (NMI) будят процессор — как на реальном железе.
        if (ROSC_ENBL || (SYS_CTRL & IO_SYS_CTRL_32K_ENBL)) {
            timersClock(4);
        }
        return 4;
    }

    uint8_t opcode = ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()];
    PC = (PC + 1) & 0xFFFF;

    int cycles = (this->*executeTable[opcode])();
    timersClock(cycles);
    return cycles;
}


// ============================================================
// ВСЕ ИНСТРУКЦИИ
// ============================================================

// ---- 0x00: BRK ----
int SPLB20Core::op_brk() {
    BF = 1;
    PC = (PC + 1) & 0xFFFF;
    writeMem(SP, (PC >> 8) & 0xFF);
    SP = (SP - 1) & 0xFF;
    writeMem(SP, PC & 0xFF);
    SP = (SP - 1) & 0xFF;
    writeMem(SP, ps());
    SP = (SP - 1) & 0xFF;
    goVector(VADDR_IRQ);
    return 7;
}

// ---- 0x05: ORA zp ----
int SPLB20Core::op_ora_zp() {
    uint8_t addr = ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()];
    PC = (PC + 1) & 0xFFFF;
    A |= readMem(addr);
    NF = (A >> 7) & 0x1;
    ZF = (A == 0);
    return 3;
}

// ---- 0x08: PHP ----
int SPLB20Core::op_php() {
    writeMem(SP, ps());
    SP = (SP - 1) & 0xFF;
    return 3;
}

// ---- 0x09: ORA imm ----
int SPLB20Core::op_ora_imm() {
    A |= ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()];
    PC = (PC + 1) & 0xFFFF;
    NF = (A >> 7) & 0x1;
    ZF = (A == 0);
    return 2;
}

// ---- 0x10: BPL ----
int SPLB20Core::op_bpl() {
    if (!NF) {
        int8_t offset = static_cast<int8_t>(ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()]);
        PC = (PC + 1) & 0xFFFF;
        uint16_t oldPC = PC;
        PC = (PC + offset) & 0xFFFF;
        return 3 + ((PC ^ oldPC) > 0xFF);
    }
    PC = (PC + 1) & 0xFFFF;
    return 2;
}

// ---- 0x18: CLC ----
int SPLB20Core::op_clc() {
    CF = 0;
    return 2;
}

// ---- 0x20: JSR ----
int SPLB20Core::op_jsr_abs() {
    uint16_t addr = ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()] |
                    (ROM[(PC + 1 - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()] << 8);
    PC = (PC + 2) & 0xFFFF;
    uint16_t retAddr = (PC - 1) & 0xFFFF;
    writeMem(SP, (retAddr >> 8) & 0xFF);
    SP = (SP - 1) & 0xFF;
    writeMem(SP, retAddr & 0xFF);
    SP = (SP - 1) & 0xFF;
    PC = addr;
    return 6;
}

// ---- 0x24: BIT zp ----
int SPLB20Core::op_bit_zp() {
    uint8_t addr = ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()];
    PC = (PC + 1) & 0xFFFF;
    uint8_t value = readMem(addr);
    NF = (value >> 7) & 0x1;
    VF = (value & 0x40) ? 1 : 0;
    ZF = ((A & value) == 0);
    return 3;
}

// ---- 0x25: AND zp ----
int SPLB20Core::op_and_zp() {
    uint8_t addr = ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()];
    PC = (PC + 1) & 0xFFFF;
    A &= readMem(addr);
    NF = (A >> 7) & 0x1;
    ZF = (A == 0);
    return 3;
}

// ---- 0x26: ROL zp ----
int SPLB20Core::op_rol_zp() {
    uint8_t addr = ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()];
    PC = (PC + 1) & 0xFFFF;
    uint8_t value = readMem(addr);
    uint16_t result = (value << 1) | CF;
    writeMem(addr, result & 0xFF);
    NF = (result & 0x80) ? 1 : 0;
    ZF = ((result & 0xFF) == 0);
    CF = (result > 0xFF) ? 1 : 0;
    return 5;
}

// ---- 0x28: PLP ----
int SPLB20Core::op_plp() {
    SP = (SP + 1) & 0xFF;
    setPS(readMem(SP));
    return 4;
}

// ---- 0x29: AND imm ----
int SPLB20Core::op_and_imm() {
    A &= ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()];
    PC = (PC + 1) & 0xFFFF;
    NF = (A >> 7) & 0x1;
    ZF = (A == 0);
    return 2;
}

// ---- 0x2A: ROL A ----
int SPLB20Core::op_rol_a() {
    uint16_t result = (A << 1) | CF;
    A = result & 0xFF;
    NF = (result & 0x80) ? 1 : 0;
    ZF = ((result & 0xFF) == 0);
    CF = (result > 0xFF) ? 1 : 0;
    return 2;
}

// ---- 0x2C: BIT abs ----
int SPLB20Core::op_bit_abs() {
    uint16_t addr = ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()] |
                    (ROM[(PC + 1 - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()] << 8);
    PC = (PC + 2) & 0xFFFF;
    uint8_t value = readMem(addr);
    NF = (value >> 7) & 0x1;
    VF = (value & 0x40) ? 1 : 0;
    ZF = ((A & value) == 0);
    return 4;
}

// ---- 0x30: BMI ----
int SPLB20Core::op_bmi() {
    if (NF) {
        int8_t offset = static_cast<int8_t>(ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()]);
        PC = (PC + 1) & 0xFFFF;
        uint16_t oldPC = PC;
        PC = (PC + offset) & 0xFFFF;
        return 3 + ((PC ^ oldPC) > 0xFF);
    }
    PC = (PC + 1) & 0xFFFF;
    return 2;
}

// ---- 0x38: SEC ----
int SPLB20Core::op_sec() {
    CF = 1;
    return 2;
}

// ---- 0x40: RTI ----
int SPLB20Core::op_rti() {
    SP = (SP + 1) & 0xFF;
    setPS(readMem(SP));
    SP = (SP + 1) & 0xFF;
    PC = readMem(SP);
    SP = (SP + 1) & 0xFF;
    PC |= (readMem(SP) << 8);
    return 6;
}

// ---- 0x45: EOR zp ----
int SPLB20Core::op_eor_zp() {
    uint8_t addr = ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()];
    PC = (PC + 1) & 0xFFFF;
    A ^= readMem(addr);
    NF = (A >> 7) & 0x1;
    ZF = (A == 0);
    return 3;
}

// ---- 0x48: PHA ----
int SPLB20Core::op_pha() {
    writeMem(SP, A);
    SP = (SP - 1) & 0xFF;
    return 3;
}

// ---- 0x49: EOR imm ----
int SPLB20Core::op_eor_imm() {
    A ^= ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()];
    PC = (PC + 1) & 0xFFFF;
    NF = (A >> 7) & 0x1;
    ZF = (A == 0);
    return 2;
}

// ---- 0x4C: JMP abs ----
int SPLB20Core::op_jmp_abs() {
    PC = ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()] |
         (ROM[(PC + 1 - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()] << 8);
    return 3;
}

// ---- 0x50: BVC ----
int SPLB20Core::op_bvc() {
    if (!VF) {
        int8_t offset = static_cast<int8_t>(ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()]);
        PC = (PC + 1) & 0xFFFF;
        uint16_t oldPC = PC;
        PC = (PC + offset) & 0xFFFF;
        return 3 + ((PC ^ oldPC) > 0xFF);
    }
    PC = (PC + 1) & 0xFFFF;
    return 2;
}

// ---- 0x55: EOR zp,X ----
int SPLB20Core::op_eor_zp_x() {
    uint8_t addr = (ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()] + X) & 0xFF;
    PC = (PC + 1) & 0xFFFF;
    A ^= readMem(addr);
    NF = (A >> 7) & 0x1;
    ZF = (A == 0);
    return 4;
}

// ---- 0x58: CLI ----
int SPLB20Core::op_cli() {
    IF = 0;
    return 2;
}

// ---- 0x60: RTS ----
int SPLB20Core::op_rts() {
    SP = (SP + 1) & 0xFF;
    PC = readMem(SP);
    SP = (SP + 1) & 0xFF;
    PC |= (readMem(SP) << 8);
    PC = (PC + 1) & 0xFFFF;
    return 6;
}

// ---- 0x65: ADC zp ----
int SPLB20Core::op_adc_zp() {
    uint8_t addr = ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()];
    PC = (PC + 1) & 0xFFFF;
    adc(readMem(addr));
    return 3;
}

// ---- 0x66: ROR zp ----
int SPLB20Core::op_ror_zp() {
    uint8_t addr = ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()];
    PC = (PC + 1) & 0xFFFF;
    uint8_t value = readMem(addr);
    uint8_t newCF = value & 0x01;
    uint8_t result = (value >> 1) | (CF << 7);
    writeMem(addr, result);
    NF = CF;
    ZF = ((result & 0xFF) == 0);
    CF = newCF;
    return 5;
}

// ---- 0x68: PLA ----
int SPLB20Core::op_pla() {
    SP = (SP + 1) & 0xFF;
    A = readMem(SP);
    NF = (A >> 7) & 0x1;
    ZF = (A == 0);
    return 4;
}

// ---- 0x69: ADC imm ----
int SPLB20Core::op_adc_imm() {
    adc(ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()]);
    PC = (PC + 1) & 0xFFFF;
    return 2;
}

// ---- 0x6A: ROR A ----
int SPLB20Core::op_ror_a() {
    uint8_t newCF = A & 0x01;
    A = (A >> 1) | (CF << 7);
    NF = CF;
    ZF = (A == 0);
    CF = newCF;
    return 2;
}

// ---- 0x6C: JMP ind ----
int SPLB20Core::op_jmp_ind() {
    uint16_t addr = ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()] |
                    (ROM[(PC + 1 - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()] << 8);
    PC = (PC + 2) & 0xFFFF;
    uint16_t dest = readMem(addr) | (readMem((addr + 1) & 0xFFFF) << 8);
    PC = dest;
    return 6;
}

// ---- 0x70: BVS ----
int SPLB20Core::op_bvs() {
    if (VF) {
        int8_t offset = static_cast<int8_t>(ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()]);
        PC = (PC + 1) & 0xFFFF;
        uint16_t oldPC = PC;
        PC = (PC + offset) & 0xFFFF;
        return 3 + ((PC ^ oldPC) > 0xFF);
    }
    PC = (PC + 1) & 0xFFFF;
    return 2;
}

// ---- 0x78: SEI ----
int SPLB20Core::op_sei() {
    IF = 1;
    return 2;
}

// ---- 0x81: STA (ind,X) ----
int SPLB20Core::op_sta_ind_x() {
    uint8_t base = ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()];
    PC = (PC + 1) & 0xFFFF;
    uint8_t addrLow = (base + X) & 0xFF;
    uint16_t addr = readMem(addrLow) | (readMem((addrLow + 1) & 0xFF) << 8);
    writeMem(addr, A);
    return 6;
}

// ---- 0x85: STA zp ----
int SPLB20Core::op_sta_zp() {
    uint8_t addr = ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()];
    PC = (PC + 1) & 0xFFFF;
    writeMem(addr, A);
    return 3;
}

// ---- 0x86: STX zp ----
int SPLB20Core::op_stx_zp() {
    uint8_t addr = ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()];
    PC = (PC + 1) & 0xFFFF;
    writeMem(addr, X);
    return 3;
}

// ---- 0x8A: TXA ----
int SPLB20Core::op_txa() {
    A = X;
    NF = (A >> 7) & 0x1;
    ZF = (A == 0);
    return 2;
}

// ---- 0x8E: STX abs ----
int SPLB20Core::op_stx_abs() {
    uint16_t addr = ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()] |
                    (ROM[(PC + 1 - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()] << 8);
    PC = (PC + 2) & 0xFFFF;
    writeMem(addr, X);
    return 4;
}

// ---- 0x90: BCC ----
int SPLB20Core::op_bcc() {
    if (!CF) {
        int8_t offset = static_cast<int8_t>(ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()]);
        PC = (PC + 1) & 0xFFFF;
        uint16_t oldPC = PC;
        PC = (PC + offset) & 0xFFFF;
        return 3 + ((PC ^ oldPC) > 0xFF);
    }
    PC = (PC + 1) & 0xFFFF;
    return 2;
}

// ---- 0x95: STA zp,X ----
int SPLB20Core::op_sta_zp_x() {
    uint8_t addr = (ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()] + X) & 0xFF;
    PC = (PC + 1) & 0xFFFF;
    writeMem(addr, A);
    return 4;
}

// ---- 0x9A: TXS ----
int SPLB20Core::op_txs() {
    SP = X;
    return 2;
}

// ---- 0xA1: LDA (ind,X) ----
int SPLB20Core::op_lda_ind_x() {
    uint8_t base = ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()];
    PC = (PC + 1) & 0xFFFF;
    uint8_t addrLow = (base + X) & 0xFF;
    uint16_t addr = readMem(addrLow) | (readMem((addrLow + 1) & 0xFF) << 8);
    A = readMem(addr);
    NF = (A >> 7) & 0x1;
    ZF = (A == 0);
    return 6;
}

// ---- 0xA2: LDX imm ----
int SPLB20Core::op_ldx_imm() {
    X = ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()];
    PC = (PC + 1) & 0xFFFF;
    NF = (X >> 7) & 0x1;
    ZF = (X == 0);
    return 2;
}

// ---- 0xA5: LDA zp ----
int SPLB20Core::op_lda_zp() {
    uint8_t addr = ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()];
    PC = (PC + 1) & 0xFFFF;
    A = readMem(addr);
    NF = (A >> 7) & 0x1;
    ZF = (A == 0);
    return 3;
}

// ---- 0xA6: LDX zp ----
int SPLB20Core::op_ldx_zp() {
    uint8_t addr = ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()];
    PC = (PC + 1) & 0xFFFF;
    X = readMem(addr);
    NF = (X >> 7) & 0x1;
    ZF = (X == 0);
    return 3;
}

// ---- 0xA9: LDA imm ----
int SPLB20Core::op_lda_imm() {
    A = ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()];
    PC = (PC + 1) & 0xFFFF;
    NF = (A >> 7) & 0x1;
    ZF = (A == 0);
    return 2;
}

// ---- 0xAA: TAX ----
int SPLB20Core::op_tax() {
    X = A;
    NF = (X >> 7) & 0x1;
    ZF = (X == 0);
    return 2;
}

// ---- 0xAD: LDA abs ----
int SPLB20Core::op_lda_abs() {
    uint16_t addr = ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()] |
                    (ROM[(PC + 1 - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()] << 8);
    PC = (PC + 2) & 0xFFFF;
    A = readMem(addr);
    NF = (A >> 7) & 0x1;
    ZF = (A == 0);
    return 4;
}

// ---- 0xAE: LDX abs ----
int SPLB20Core::op_ldx_abs() {
    uint16_t addr = ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()] |
                    (ROM[(PC + 1 - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()] << 8);
    PC = (PC + 2) & 0xFFFF;
    X = readMem(addr);
    NF = (X >> 7) & 0x1;
    ZF = (X == 0);
    return 4;
}

// ---- 0xB0: BCS ----
int SPLB20Core::op_bcs() {
    if (CF) {
        int8_t offset = static_cast<int8_t>(ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()]);
        PC = (PC + 1) & 0xFFFF;
        uint16_t oldPC = PC;
        PC = (PC + offset) & 0xFFFF;
        return 3 + ((PC ^ oldPC) > 0xFF);
    }
    PC = (PC + 1) & 0xFFFF;
    return 2;
}

// ---- 0xB5: LDA zp,X ----
int SPLB20Core::op_lda_zp_x() {
    uint8_t addr = (ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()] + X) & 0xFF;
    PC = (PC + 1) & 0xFFFF;
    A = readMem(addr);
    NF = (A >> 7) & 0x1;
    ZF = (A == 0);
    return 4;
}

// ---- 0xB8: CLV ----
int SPLB20Core::op_clv() {
    VF = 0;
    return 2;
}

// ---- 0xBA: TSX ----
int SPLB20Core::op_tsx() {
    X = SP;
    NF = (X >> 7) & 0x1;
    ZF = (X == 0);
    return 2;
}

// ---- 0xBD: LDA abs,X ----
int SPLB20Core::op_lda_abs_x() {
    uint16_t base = ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()] |
                    (ROM[(PC + 1 - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()] << 8);
    PC = (PC + 2) & 0xFFFF;
    uint16_t addr = (base + X) & 0xFFFF;
    A = readMem(addr);
    NF = (A >> 7) & 0x1;
    ZF = (A == 0);
    return 4 + ((base ^ addr) > 0xFF);
}

// ---- 0xC0: CPX imm ----
int SPLB20Core::op_cpx_imm() {
    uint16_t result = X - ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()];
    PC = (PC + 1) & 0xFFFF;
    NF = (result >> 7) & 0x1;
    ZF = ((result & 0xFF) == 0);
    CF = (result >= 0) ? 1 : 0;
    return 2;
}

// ---- 0xC4: CPX zp ----
int SPLB20Core::op_cpx_zp() {
    uint8_t addr = ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()];
    PC = (PC + 1) & 0xFFFF;
    uint16_t result = X - readMem(addr);
    NF = (result >> 7) & 0x1;
    ZF = ((result & 0xFF) == 0);
    CF = (result >= 0) ? 1 : 0;
    return 3;
}

// ---- 0xC5: CMP zp ----
int SPLB20Core::op_cmp_zp() {
    uint8_t addr = ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()];
    PC = (PC + 1) & 0xFFFF;
    uint16_t result = A - readMem(addr);
    NF = (result >> 7) & 0x1;
    ZF = ((result & 0xFF) == 0);
    CF = (result >= 0) ? 1 : 0;
    return 3;
}

// ---- 0xC6: DEC zp ----
int SPLB20Core::op_dec_zp() {
    uint8_t addr = ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()];
    PC = (PC + 1) & 0xFFFF;
    uint8_t value = (readMem(addr) - 1) & 0xFF;
    writeMem(addr, value);
    NF = (value >> 7) & 0x1;
    ZF = (value == 0);
    return 5;
}

// ---- 0xC9: CMP imm ----
int SPLB20Core::op_cmp_imm() {
    uint16_t result = A - ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()];
    PC = (PC + 1) & 0xFFFF;
    NF = (result >> 7) & 0x1;
    ZF = ((result & 0xFF) == 0);
    CF = (result >= 0) ? 1 : 0;
    return 2;
}

// ---- 0xCA: DEX ----
int SPLB20Core::op_dex() {
    X = (X - 1) & 0xFF;
    NF = (X >> 7) & 0x1;
    ZF = (X == 0);
    return 2;
}

// ---- 0xD0: BNE ----
int SPLB20Core::op_bne() {
    if (!ZF) {
        int8_t offset = static_cast<int8_t>(ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()]);
        PC = (PC + 1) & 0xFFFF;
        uint16_t oldPC = PC;
        PC = (PC + offset) & 0xFFFF;
        return 3 + ((PC ^ oldPC) > 0xFF);
    }
    PC = (PC + 1) & 0xFFFF;
    return 2;
}

// ---- 0xD5: CMP zp,X ----
int SPLB20Core::op_cmp_zp_x() {
    uint8_t addr = (ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()] + X) & 0xFF;
    PC = (PC + 1) & 0xFFFF;
    uint16_t result = A - readMem(addr);
    NF = (result >> 7) & 0x1;
    ZF = ((result & 0xFF) == 0);
    CF = (result >= 0) ? 1 : 0;
    return 4;
}

// ---- 0xD6: DEC zp,X ----
int SPLB20Core::op_dec_zp_x() {
    uint8_t addr = (ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()] + X) & 0xFF;
    PC = (PC + 1) & 0xFFFF;
    uint8_t value = (readMem(addr) - 1) & 0xFF;
    writeMem(addr, value);
    NF = (value >> 7) & 0x1;
    ZF = (value == 0);
    return 6;
}


// ---- 0xE5: SBC zp ----
int SPLB20Core::op_sbc_zp() {
    uint8_t addr = ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()];
    PC = (PC + 1) & 0xFFFF;
    sbc(readMem(addr));
    return 3;
}

// ---- 0xE6: INC zp ----
int SPLB20Core::op_inc_zp() {
    uint8_t addr = ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()];
    PC = (PC + 1) & 0xFFFF;
    uint8_t value = (readMem(addr) + 1) & 0xFF;
    writeMem(addr, value);
    NF = (value >> 7) & 0x1;
    ZF = (value == 0);
    return 5;
}

// ---- 0xE8: INX ----
int SPLB20Core::op_inx() {
    X = (X + 1) & 0xFF;
    NF = (X >> 7) & 0x1;
    ZF = (X == 0);
    return 2;
}

// ---- 0xE9: SBC imm ----
int SPLB20Core::op_sbc_imm() {
    sbc(ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()]);
    PC = (PC + 1) & 0xFFFF;
    return 2;
}

// ---- 0xEA: NOP ----
int SPLB20Core::op_nop() {
    return 2;
}

// ---- 0xF0: BEQ ----
int SPLB20Core::op_beq() {
    if (ZF) {
        int8_t offset = static_cast<int8_t>(ROM[(PC - (ADDRESS_SPACE_SIZE - ROM.size())) % ROM.size()]);
        PC = (PC + 1) & 0xFFFF;
        uint16_t oldPC = PC;
        PC = (PC + offset) & 0xFFFF;
        return 3 + ((PC ^ oldPC) > 0xFF);
    }
    PC = (PC + 1) & 0xFFFF;
    return 2;
}

// ---- 0xF8: SED ----
int SPLB20Core::op_sed() {
    DF = 1;
    return 2;
}

// ---- Заглушка ----
int SPLB20Core::op_dummy() {
    LOGD("Illegal instruction at PC=0x%04X", PC - 1);
    return 2;
}

// ============================================================
// СОСТОЯНИЕ ДЛЯ SNAPSHOT-ОВ (libretro save states)
// ============================================================
// Снапшот серийный и платформонезависимый: никакой сериализации
// указателей и структур, только плоский массив байт.
// ROM и параметры конструктора (clock, nonCrystalMode) не
// сохраняются — они восстанавливаются при загрузке игры.

size_t SPLB20Core::stateSize() const {
    size_t s = 0;
    s += RAM.size() + DATA_RAM.size() + LCD_RAM.size(); // память
    s += 2;                 // PC
    s += 4;                 // A, X, Y, SP
    s += 1;                 // регистр флагов
    s += 13;                // portAInput, PDIR/PCFG/PLATCH/PULLUP,
                            // LCD_CFG, LCD_BIAS, SYS_CTRL, INT_CFG, IREQ,
                            // TC_PRESET, PRESCALAR, KEYSCAN_CTRL
    s += 1;                 // ROSC_ENBL | CPU_ENBL (2 бита)
    s += 3 * sizeof(int);   // счётчики таймеров
    return s;
}

void SPLB20Core::saveState(uint8_t* p) const {
    uint8_t* q = p;
    memcpy(q, RAM.data(),      RAM.size());      q += RAM.size();
    memcpy(q, DATA_RAM.data(), DATA_RAM.size()); q += DATA_RAM.size();
    memcpy(q, LCD_RAM.data(),  LCD_RAM.size());  q += LCD_RAM.size();
    *q++ = PC & 0xFF;  *q++ = (PC >> 8) & 0xFF;
    *q++ = A; *q++ = X; *q++ = Y; *q++ = SP;
    *q++ = ps();
    *q++ = portAInput; *q++ = PDIR_PA;  *q++ = PCFG_PA;
    *q++ = PLATCH_PA;  *q++ = PULLUP_PA;
    *q++ = LCD_CFG;    *q++ = LCD_BIAS;
    *q++ = SYS_CTRL;   *q++ = INT_CFG;  *q++ = IREQ;
    *q++ = TC_PRESET;  *q++ = PRESCALAR; *q++ = KEYSCAN_CTRL;
    *q++ = (uint8_t)((ROSC_ENBL ? 1 : 0) | (CPU_ENBL ? 2 : 0));
    memcpy(q, &timerCounter,  sizeof(int)); q += sizeof(int);
    memcpy(q, &T2HZCounter,   sizeof(int)); q += sizeof(int);
    memcpy(q, &T128HZCounter, sizeof(int)); q += sizeof(int);
}

void SPLB20Core::loadState(const uint8_t* p) {
    const uint8_t* q = p;
    memcpy(RAM.data(),      q, RAM.size());      q += RAM.size();
    memcpy(DATA_RAM.data(), q, DATA_RAM.size()); q += DATA_RAM.size();
    memcpy(LCD_RAM.data(),  q, LCD_RAM.size());  q += LCD_RAM.size();
    PC = q[0] | (q[1] << 8); q += 2;
    A = q[0]; X = q[1]; Y = q[2]; SP = q[3]; q += 4;
    setPS(*q++);
    portAInput = *q++; PDIR_PA = *q++; PCFG_PA = *q++;
    PLATCH_PA  = *q++; PULLUP_PA = *q++;
    LCD_CFG = *q++; LCD_BIAS = *q++;
    SYS_CTRL = *q++; INT_CFG = *q++; IREQ = *q++;
    TC_PRESET = *q++; PRESCALAR = *q++; KEYSCAN_CTRL = *q++;
    uint8_t en = *q++;
    ROSC_ENBL = (en & 1) != 0;
    CPU_ENBL  = (en & 2) != 0;
    memcpy(&timerCounter,  q, sizeof(int)); q += sizeof(int);
    memcpy(&T2HZCounter,   q, sizeof(int)); q += sizeof(int);
    memcpy(&T128HZCounter, q, sizeof(int)); q += sizeof(int);
}

// ============================================================
// ВНЕШНИЙ ИНТЕРФЕЙС
// ============================================================

void SPLB20Core::setPortAInput(uint8_t pressed) {
    // pressed: бит = 1, если кнопка сейчас зажата (пин к земле)
    uint8_t now = portInput[0];      // биты, удерживаемые к земле сейчас
    uint8_t changed = pressed ^ now;
    if (!changed)
        return;

    for (uint8_t bit = 0x01; bit; bit <<= 1) {
        if (!(changed & bit))
            continue;
        if (pressed & bit)
            pinHandler(bit, 0);      // нажатие: пин к земле
        else
            pinHandler(bit, -1);     // отпускание: пин «плавает»
    }
}


void SPLB20Core::setSoundEnable(bool enable) {
    soundEnable = enable;
}


void SPLB20Core::dumpState() const {
    LOGD("PC=%04X A=%02X X=%02X Y=%02X SP=%02X", PC, A, X, Y, SP);
    LOGD("NF=%d VF=%d BF=%d DF=%d IF=%d ZF=%d CF=%d", NF, VF, BF, DF, IF, ZF, CF);
}
