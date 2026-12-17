// SPLB20Core.h
#pragma once

#include <cstdint>
#include <cstddef>
#include <array>
#include <vector>
#include <functional>

class ROM; // Предварительное объявление

class SPLB20Core {
public:
    // Конструктор принимает ROM и конфигурацию
    SPLB20Core(const std::vector<uint8_t>& romData, int clock, bool nonCrystalMode = false);
    ~SPLB20Core();

    uint8_t pullupExt = 0;          // <- тип объявляется один раз здесь

    // Основные методы
    void reset();
    int clock(); // Выполняет одну инструкцию, возвращает такты
    void setPortAInput(uint8_t value); // Установка состояния порта PA (кнопки)
	    // пины порта A: [0] — прижаты к земле (нажаты), [1] — на высоком уровне
    uint8_t portInput[2];
    void    pinHandler(uint8_t mask, int level);
    uint8_t portReadPA() const;

    void setSoundEnable(bool enable); // Включение/выключение звука

    // Получение состояния
    std::array<uint8_t, 0x40> getLCDRAM() const { return LCD_RAM; }
    uint16_t getPC() const { return PC; }
    uint8_t getA() const { return A; }
    uint8_t getX() const { return X; }
    uint8_t getY() const { return Y; }
    uint8_t getSP() const { return SP; }

    // Сохранение/загрузка полного состояния (нужно для снапшотов libretro)
    size_t stateSize() const;
    void saveState(uint8_t* dst) const;
    void loadState(const uint8_t* src);

    // Для отладки
    void dumpState() const;
    // Частота тона пьезо (Гц), 0 = тишина. Логика как в SPLB20Sound.py.
    float buzzerFrequency() const;
private:
    // ---- ПАМЯТЬ ----
    std::vector<uint8_t> ROM;
    std::array<uint8_t, 0x80> RAM;
    std::array<uint8_t, 0x800> DATA_RAM;
    std::array<uint8_t, 0x40> LCD_RAM;

    // ---- РЕГИСТРЫ ПРОЦЕССОРА ----
    uint16_t PC;
    uint8_t A, X, Y, SP;
    uint8_t NF, VF, BF, DF, IF, ZF, CF;

    // ---- РЕГИСТРЫ ВВОДА-ВЫВОДА ----
    // Port A
    uint8_t PDIR_PA;     // Direction (0=input, 1=output)
    uint8_t PCFG_PA;     // Configuration (output latch)
    uint8_t PLATCH_PA;   // Output latch
    uint8_t PULLUP_PA;   // Internal pull-up
    uint8_t portAInput;  // External input (buttons)

    // LCD
    uint8_t LCD_CFG;
    uint8_t LCD_BIAS;

    // Система
    uint8_t SYS_CTRL;
    uint8_t INT_CFG;
    uint8_t IREQ;

    // Таймеры
    uint8_t TC_PRESET;
    int     TC;          // счётчик (в Python _TC, может уходить в минус перед перезагрузкой)
    bool soundEnable = false;   // аналог _sound._enable

    uint8_t PRESCALAR;
    uint8_t KEYSCAN_CTRL;
    int timerCounter;
    int T2HZCounter;
    int T128HZCounter;

    // Управление
    bool ROSC_ENBL;
    bool CPU_ENBL;
    bool nonCrystalMode;
    float subClockDiv;
    int clockSpeed;

    // ---- ТАБЛИЦА ИНСТРУКЦИЙ ----
    using InstrPtr = int (SPLB20Core::*)();
    std::array<InstrPtr, 256> executeTable;
    void initExecuteTable();

    // ---- ВСПОМОГАТЕЛЬНЫЕ МЕТОДЫ ----
    uint8_t readMem(uint16_t addr);
    void writeMem(uint16_t addr, uint8_t value);
    void goVector(uint16_t addr);
    void timersClock(int execCycles);
    void NMI();
    void IRQ();
    uint8_t ps() const;
    void setPS(uint8_t ps);
    void adc(uint8_t operand);
    void sbc(uint8_t operand);

    // ---- ВСЕ ИНСТРУКЦИИ ----
    int op_brk();
    int op_ora_zp();
    int op_php();
    int op_ora_imm();
    int op_bpl();
    int op_clc();
    int op_jsr_abs();
    int op_bit_zp();
    int op_and_zp();
    int op_rol_zp();
    int op_plp();
    int op_and_imm();
    int op_rol_a();
    int op_bit_abs();
    int op_bmi();
    int op_sec();

    int op_rti();
    int op_eor_zp();
    int op_pha();
    int op_eor_imm();
    int op_jmp_abs();
    int op_bvc();
    int op_eor_zp_x();
    int op_cli();
    int op_rts();
    int op_adc_zp();
    int op_ror_zp();
    int op_pla();
    int op_adc_imm();
    int op_ror_a();
    int op_jmp_ind();
    int op_bvs();
    int op_sei();

    int op_sta_ind_x();
    int op_sta_zp();
    int op_stx_zp();
    int op_txa();
    int op_stx_abs();
    int op_bcc();
    int op_sta_zp_x();
    int op_txs();
    int op_lda_ind_x();
    int op_ldx_imm();
    int op_lda_zp();
    int op_ldx_zp();
    int op_lda_imm();
    int op_tax();
    int op_lda_abs();
    int op_ldx_abs();
    int op_bcs();
    int op_lda_zp_x();
    int op_clv();
    int op_tsx();
    int op_lda_abs_x();

    int op_cmp_zp();
    int op_dec_zp();
    int op_cmp_imm();
    int op_dex();
    int op_bne();
    int op_cmp_zp_x();
    int op_dec_zp_x();
    int op_cpx_imm();
    int op_cpx_zp();
    int op_sbc_zp();
    int op_inc_zp();
    int op_inx();
    int op_sbc_imm();
    int op_nop();
    int op_beq();
    int op_sed();

    int op_dummy();
};
