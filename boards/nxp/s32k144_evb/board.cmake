# Copyright 2026 NXP
# SPDX-License-Identifier: Apache-2.0

board_runner_args(jlink
  "--device=S32K144"
  "--speed=4000"
  "--iface=swd"
  "--reset"
)

include(${ZEPHYR_BASE}/boards/common/jlink.board.cmake)
