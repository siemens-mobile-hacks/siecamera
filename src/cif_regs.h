/* SPDX-License-Identifier: MIT */
/*
 * The PMB8876 CIF's registers and fields, named as the pmb887x bsp names them (MIT;
 * lib/data/modules/CIF.cfg and lib/gen/pmb8876_regs.h at commit dcbb44a, from hardware probes).
 * Registers are offsets from the block's base here, since the port does the access.
 */
#pragma once

#define CIF_CLC          0x000
#define CIF_ID           0x008
#define CIF_CTRL         0x020
#define CIF_INPUT_CONFIG 0x024
#define CIF_STAT         0x028
#define CIF_BUF_Y        0x02c
#define CIF_BUF_CB       0x030
#define CIF_BUF_CR       0x034
#define CIF_BUF_SIZE     0x038
#define CIF_OUT_WIDTH0   0x048
#define CIF_HSCALE       0x070
#define CIF_VSCALE       0x074
#define CIF_OUT_WIDTH1   0x07c
#define CIF_WIN_X        0x080
#define CIF_WIN_Y        0x084
#define CIF_WIN_W        0x088
#define CIF_WIN_H        0x08c
#define CIF_ERRIRQSM     0x090
#define CIF_ERRIRQSS     0x094
#define CIF_ERRIRQSC     0x098
#define CIF_IMSC         0x0a4
#define CIF_MIS          0x0a8
#define CIF_ICR          0x0ac

#define CIF_CTRL_MODE             (3u << 1)
#define CIF_CTRL_MODE_STOP        0x0u
#define CIF_CTRL_MODE_SINGLE      0x2u
#define CIF_CTRL_MODE_PREPARE     0x4u
#define CIF_CTRL_SCALE_EN         (1u << 4)
#define CIF_CTRL_FORMAT           (7u << 5)
#define CIF_CTRL_FORMAT_SHIFT     5
#define CIF_CTRL_FORMAT_MBL420    0x40u
#define CIF_CTRL_FORMAT_PLANAR420 0x80u
#define CIF_CTRL_WIN_EN           (1u << 8)
#define CIF_CTRL_UNK9             (1u << 9)
#define CIF_CTRL_PLANES           (3u << 10)
#define CIF_CTRL_PLANES_ONE       0x400u
#define CIF_CTRL_PLANES_THREE     0x800u

#define CIF_INPUT_CONFIG_EN        (1u << 0)
#define CIF_INPUT_CONFIG_HREF_POL  (1u << 1)
#define CIF_INPUT_CONFIG_VSYNC_POL (1u << 2)
#define CIF_INPUT_CONFIG_UNK4      (1u << 4)
#define CIF_INPUT_CONFIG_MODE      (3u << 7)
#define CIF_INPUT_CONFIG_MODE_YUV  0x100u
#define CIF_INPUT_CONFIG_SYNC_PCLK (1u << 10)

#define CIF_STAT_BUSY (1u << 16)

#define CIF_ERRIRQSM_INPUT_END (1u << 0)
#define CIF_ERRIRQSM_OVERRUN   (1u << 1)
#define CIF_ERRIRQSM_UNK2      (1u << 2)

/* RIS, IMSC, MIS and ICR share their bits. */
#define CIF_MIS_MBL   (1u << 0)
#define CIF_MIS_FRAME (1u << 1)
#define CIF_MIS_ERR   (1u << 2)
#define CIF_IRQ_ALL   (CIF_MIS_MBL | CIF_MIS_FRAME | CIF_MIS_ERR)
