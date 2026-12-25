/* SPDX-License-Identifier: GPL-2.0-only OR BSD-2-Clause */
/*
 * Copyright (c) 2022, Qualcomm Innovation Center, Inc. All rights reserved.
 */

#ifndef _DT_BINDINGS_CLK_QCOM_DISP_CC_SM6450_H
#define _DT_BINDINGS_CLK_QCOM_DISP_CC_SM6450_H

/* DISP_CC clocks */
#define DISP_CC_MDSS_AHB1_CLK                    0
#define DISP_CC_MDSS_AHB_CLK                     1
#define DISP_CC_MDSS_AHB_CLK_SRC                 2
#define DISP_CC_MDSS_BYTE0_CLK                   3
#define DISP_CC_MDSS_BYTE0_CLK_SRC               4
#define DISP_CC_MDSS_BYTE0_DIV_CLK_SRC           5
#define DISP_CC_MDSS_BYTE0_INTF_CLK              6
#define DISP_CC_MDSS_ESC0_CLK                    7
#define DISP_CC_MDSS_ESC0_CLK_SRC                8
#define DISP_CC_MDSS_MDP1_CLK                    9
#define DISP_CC_MDSS_MDP_CLK                     10
#define DISP_CC_MDSS_MDP_CLK_SRC                 11
#define DISP_CC_MDSS_MDP_LUT1_CLK                12
#define DISP_CC_MDSS_MDP_LUT_CLK                 13
#define DISP_CC_MDSS_NON_GDSC_AHB_CLK            14
#define DISP_CC_MDSS_PCLK0_CLK                   15
#define DISP_CC_MDSS_PCLK0_CLK_SRC               16
#define DISP_CC_MDSS_RSCC_AHB_CLK                17
#define DISP_CC_MDSS_RSCC_VSYNC_CLK              18
#define DISP_CC_MDSS_VSYNC1_CLK                  19
#define DISP_CC_MDSS_VSYNC_CLK                   20
#define DISP_CC_MDSS_VSYNC_CLK_SRC               21
#define DISP_CC_PLL0                             22
#define DISP_CC_PLL1                             23

/* DISP_CC resets */
#define DISP_CC_MDSS_CORE_BCR 0
#define DISP_CC_MDSS_RSCC_BCR 1

/* DISP_CC GDSCR */
#define MDSS_GDSC 0

#endif
