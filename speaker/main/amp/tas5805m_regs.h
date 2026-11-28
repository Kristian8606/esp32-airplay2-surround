#pragma once

/*
 * TAS5805M registers used by amp_tas5805m.c. Every value is from TI's
 * datasheet SLASEH5D (TAS5805M, revised November 2020); the section is
 * named beside it. All are in book 0, page 0 (7.5.2.5).
 */

/* 7.5.2: the 7-bit I2C address is 0b01011xx; the two low bits come from
 * the resistor on ADR/FAULT to DVDD (Table 7-5): 4.7 kOhm 0x2C,
 * 15 kOhm 0x2D, 47 kOhm 0x2E, 120 kOhm 0x2F. */
#define TAS_I2C_ADDR_FIRST 0x2CU
#define TAS_I2C_ADDR_LAST  0x2FU

/* 7.5.2.5: register 0 selects the page; register 0x7F on page 0 selects
 * the book. */
#define TAS_REG_PAGE 0x00U
#define TAS_REG_BOOK 0x7FU

/* 7.6.1.2 DEVICE_CTRL_1 (0x02), reset 0x00. */
#define TAS_REG_DEVICE_CTRL_1   0x02U
#define TAS_FSW_768K            (0x0U << 4) /* FSW_SEL 000 */
#define TAS_DAMP_PBTL           (1U << 2)   /* 0 BTL, 1 PBTL */
#define TAS_DAMP_MOD_BD         0x0U        /* DAMP_MOD 00 */
#define TAS_DAMP_MOD_1SPW       0x1U        /* DAMP_MOD 01 */

/* 7.6.1.3 DEVICE_CTRL_2 (0x03), reset 0x10 (DSP held in reset, Deep
 * Sleep). Bit 4 DIS_DSP, bit 3 MUTE, bits 1:0 CTRL_STATE. */
#define TAS_REG_DEVICE_CTRL_2   0x03U
#define TAS_CTRL_DIS_DSP        (1U << 4)
#define TAS_CTRL_MUTE           (1U << 3) /* soft ramp down/up */
#define TAS_STATE_DEEP_SLEEP    0x0U
#define TAS_STATE_SLEEP         0x1U
#define TAS_STATE_HIZ           0x2U
#define TAS_STATE_PLAY          0x3U

/* 7.6.1.9 SAP_CTRL1 (0x33), reset 0x02 (I2S, 24-bit). Bits 5:4
 * DATA_FORMAT (00 I2S), bits 1:0 WORD_LENGTH (11 32-bit). */
#define TAS_REG_SAP_CTRL1       0x33U
#define TAS_SAP_I2S_32BIT       0x03U

/* 7.6.1.12 FS_MON (0x37) and 7.6.1.14 CLKDET_STATUS (0x39): read only. */
#define TAS_REG_FS_MON          0x37U
#define TAS_REG_CLKDET_STATUS   0x39U

/* 7.6.1.15 DIG_VOL_CTL (0x4C), reset 0x30 = 0 dB, then -0.5 dB per step. */
#define TAS_REG_DIG_VOL         0x4CU
#define TAS_DIG_VOL_0DB         0x30U
#define TAS_DIG_VOL_MIN         0xFEU /* -103 dB; 0xFF is mute */

/* 7.6.1.20 ANA_CTRL (0x53), bits 6:5 Class-D loop bandwidth. With
 * Fsw = 768 kHz the datasheet says to select 175 kHz (11). */
#define TAS_REG_ANA_CTRL        0x53U
#define TAS_ANA_BW_175K         (0x3U << 5)

/* 7.6.1.21 AGAIN (0x54), bits 4:0, 0 dB (29.5 V peak) down to -15.5 dB in
 * 0.5 dB steps (7.3.8.1, Table 7-2). */
#define TAS_REG_AGAIN           0x54U
#define TAS_AGAIN_MAX_STEPS     31U
#define TAS_FULL_SCALE_MV       29500 /* 0 dBFS at AGAIN 0 dB, 7.3.8.1 */

/* 7.6.1.24 ADR_PIN_CTRL (0x60) bit 0 ADR_OE, and 7.6.1.25 ADR_PIN_CONFIG
 * (0x61) 01011 = ADR as FAULTZ output. */
#define TAS_REG_ADR_PIN_CTRL    0x60U
#define TAS_ADR_OE              0x01U
#define TAS_REG_ADR_PIN_CONFIG  0x61U
#define TAS_ADR_AS_FAULTZ       0x0BU

/* 7.6.1.26 DSP_MISC (0x66): bit 1 bypass DRC, bit 0 bypass EQ (both in
 * the L/R channels). */
#define TAS_REG_DSP_MISC        0x66U
#define TAS_DSP_BYPASS_DRC      (1U << 1)
#define TAS_DSP_BYPASS_EQ       (1U << 0)

/* 7.6.1.27 DIE_ID (0x67) and 7.6.1.28 POWER_STATE (0x68): read only. */
#define TAS_REG_DIE_ID          0x67U
#define TAS_REG_POWER_STATE     0x68U

/* 7.6.1.36-39: CHAN_FAULT (0x70), GLOBAL_FAULT1 (0x71), GLOBAL_FAULT2
 * (0x72), OT_WARNING (0x73). Read in one sequential read (7.5.2.4). */
#define TAS_REG_CHAN_FAULT      0x70U
#define TAS_CHAN_FAULT_DC_L     (1U << 3)
#define TAS_CHAN_FAULT_DC_R     (1U << 2)
#define TAS_CHAN_FAULT_OC_L     (1U << 1)
#define TAS_CHAN_FAULT_OC_R     (1U << 0)
#define TAS_GLOBAL1_OTP_CRC     (1U << 7)
#define TAS_GLOBAL1_BQ_WR       (1U << 6)
#define TAS_GLOBAL1_CLK         (1U << 2)
#define TAS_GLOBAL1_PVDD_OV     (1U << 1)
#define TAS_GLOBAL1_PVDD_UV     (1U << 0)
#define TAS_GLOBAL2_OTSD        (1U << 0)
#define TAS_OTW                 (1U << 2)
/* The bits these four registers can have; the rest are reserved, read 0. */
#define TAS_CHAN_FAULT_VALID    0x0FU
#define TAS_GLOBAL1_VALID       0xC7U
#define TAS_GLOBAL2_VALID       0x01U
#define TAS_OTW_VALID           0x04U

/* 7.6.1.42 MISC_CONTROL (0x76): bit 4 OTSD auto recovery (7.5.3.3.3). */
#define TAS_REG_MISC_CONTROL    0x76U
#define TAS_OTSD_AUTO_REC_EN    (1U << 4)

/* 7.6.1.43 FAULT_CLEAR (0x78): bit 7 clears the analog faults. */
#define TAS_REG_FAULT_CLEAR     0x78U
#define TAS_ANALOG_FAULT_CLEAR  0x80U

/* Timing. 7.5.3.1 Startup: PDN high, wait at least 5 ms before the I2S
 * clocks; after Hi-Z + DSP enable, wait at least 5 ms before the
 * configuration. 7.5.3.2 Shutdown: Hi-Z, then at least 6 ms (at 48 kHz
 * with the default volume ramp). 7.3.5: the clocks halted at least
 * 100 us before a new sample rate. */
#define TAS_PDN_SETTLE_MS       5U
#define TAS_DSP_SETTLE_MS       5U
#define TAS_HIZ_BEFORE_STOP_MS  6U
#define TAS_RATE_HALT_US        100U
