# SPDX-License-Identifier: GPL-3.0-or-later
# dub_render: draws DVD menu pages with dc_ui (text, pictures and buttons). The menu editor of the window and the
# authoring of the window and of the command-line program use it. It is built only with the window (DUB_BUILD_APP),
# because it needs dc_ui.

dub_add_library(render
  SOURCES
    src/menu_render.cpp
  DEPS
    deckcast::dub_engine
    deckcast::ui
  TESTS
    tests/menu_render_test.cpp
  TEST_DEPS
    dub_test_support)
