#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "TempFiles.h"
#include "rMLibTestHelper.h"

#include "YaftWidget.h"
#include "parse.h"

#include <array>
#include <fstream>
#include <memory>

#include <fcntl.h>
#include <unistd.h>

using namespace rmlib;

namespace {

const Layout test_layout = { {
  { { "a", makeCallback(1) },
    { "b", makeCallback(2), "", 0, /* width */ 2 },
    { "c", makeCallback(3) } },

  {
    { "ctrl", Ctrl },
    { "alt", Alt },
    { ":shift", Shift },
    { "<>", makeCallback(4), "^", makeCallback(5), 1, makeCallback(6) },
  },
} };

template<typename RO>
void
doKey(TestContext& ctx,
      const FindResults<RO>& ros,
      std::string_view name,
      bool down,
      const Layout& layout = test_layout) {

  bool found = false;
  int rowIdx = 0;
  int colIdx = 0;
  for (const auto& row : layout.rows) {
    for (const auto& key : row) {
      if (key.name == name) {
        found = true;
        break;
      }

      colIdx += key.width;
    }

    if (found) {
      break;
    }

    rowIdx++;
    colIdx = 0;
  }

  INFO("Key " << name << " not found");
  REQUIRE(found);

  float x = (float(colIdx) + 0.5f) / layout.numCols();
  float y = (float(rowIdx) + 0.5f) / layout.numRows();

  ctx.sendInput(down, ros, { x, y });
}

template<typename RO>
void
tapKey(TestContext& ctx,
       const FindResults<RO>& ros,
       std::string_view name,
       const Layout& layout = test_layout) {
  doKey(ctx, ros, name, true, layout);
  ctx.pump();
  doKey(ctx, ros, name, false, layout);
}

} // namespace

TEST_CASE("Keyboard", "[yaft][ui]") {
  auto ctx = TestContext::make();

  int lastCallback = -1;
  int callbackCount = 0;
  const auto updateCb = [&](auto cb) {
    if (lastCallback == cb) {
      callbackCount++;
    }
    lastCallback = cb;
  };

  const auto params = KeyboardParams{
    .layout = test_layout,
    .keymap = qwerty_keymap,
    .repeatDelay = std::chrono::milliseconds(100),
    .repeatTime = std::chrono::milliseconds(50),
  };

  constexpr auto width = 300;
  constexpr auto height = 200;
  ctx.pumpWidget(
    Center(Sized(Keyboard(nullptr, params, updateCb), width, height)));

  auto kbd = ctx.findByType<Keyboard>();

  REQUIRE_THAT(kbd, ctx.matchesGolden("yaft-keyboard.png"));

  // Test key feedback when pressing.
  doKey(ctx, kbd, "a", true);
  ctx.pump(params.repeatDelay + 3 * params.repeatTime);
  REQUIRE_THAT(kbd, ctx.matchesGolden("yaft-keyboard-down.png"));
  doKey(ctx, kbd, "a", false);
  REQUIRE(lastCallback == 1);

  // Make sure repeat works.
  CHECK(callbackCount >= 2);

  // Also make sure a wide key gets updated correctly.
  doKey(ctx, kbd, "b", true);
  ctx.pump(std::chrono::milliseconds(5));
  REQUIRE_THAT(kbd, ctx.matchesGolden("yaft-keyboard-down2.png"));
  doKey(ctx, kbd, "b", false);
  REQUIRE(lastCallback == 2);

  tapKey(ctx, kbd, "c");
  REQUIRE(lastCallback == 3);

  tapKey(ctx, kbd, ":shift");
  REQUIRE_THAT(kbd, ctx.matchesGolden("yaft-keyboard-held.png"));
  tapKey(ctx, kbd, "<>");
  REQUIRE(lastCallback == 5);

  tapKey(ctx, kbd, "<>");
  REQUIRE(lastCallback == 4);

  doKey(ctx, kbd, ":shift", true);
  ctx.pump(params.repeatDelay + params.repeatTime);
  REQUIRE_THAT(kbd, ctx.matchesGolden("yaft-keyboard-stuck.png"));
  doKey(ctx, kbd, ":shift", false);

  tapKey(ctx, kbd, "<>");
  REQUIRE(lastCallback == 5);

  tapKey(ctx, kbd, "<>");
  REQUIRE(lastCallback == 5);
  tapKey(ctx, kbd, ":shift");

  tapKey(ctx, kbd, "<>");
  REQUIRE(lastCallback == 4);

  doKey(ctx, kbd, "<>", true);
  ctx.pump(params.repeatDelay + params.repeatTime);
  doKey(ctx, kbd, "<>", false);
  REQUIRE(lastCallback == 6);
}

TEST_CASE("Yaft", "[yaft][ui]") {
  auto ctx = TestContext::make();

  std::string program = CAT_EXE;
  std::vector<char*> args = { program.data(), nullptr };

  YaftConfigAndError cfgAndErr;
  cfgAndErr.config = YaftConfig::getDefault();

  SECTION("landscape") {
    cfgAndErr.config.rotation = rmlib::Rotation::Clockwise;
    cfgAndErr.config.layout = &empty_layout;
    cfgAndErr.err = YaftConfigError{ YaftConfigError::Missing, "Error test!" };

    ctx.pumpWidget(Yaft(args.front(), args.data(), cfgAndErr));
    ctx.pump();

    auto yaft = ctx.findByType<Yaft>();
    REQUIRE_THAT(yaft, ctx.matchesGolden("yaft-landscape.png"));
  }

  SECTION("portrait") {
    cfgAndErr.config.rotation = rmlib::Rotation::None;

    ctx.pumpWidget(Yaft(args.front(), args.data(), cfgAndErr));
    ctx.pump();

    auto yaft = ctx.findByType<Yaft>();
    auto kbd = ctx.findByType<Keyboard>();
    REQUIRE_THAT(yaft, ctx.matchesGolden("yaft-init.png"));

    const auto down = [&](auto name) {
      doKey(ctx, kbd, name, true, qwerty_layout);
    };
    const auto up = [&](auto name) {
      doKey(ctx, kbd, name, false, qwerty_layout);
    };
    const auto tap = [&](auto name) { tapKey(ctx, kbd, name, qwerty_layout); };

    tap("a");
    tap(":shift");
    tap("a");
    tap(":enter");
    ctx.pump();
    REQUIRE_THAT(yaft, ctx.matchesGolden("yaft-aA.png"));

    SECTION("Hide") {
      down("esc");
      ctx.pump(std::chrono::milliseconds(1200));
      up("esc");
      REQUIRE_THAT(yaft, ctx.matchesGolden("yaft-hidden.png"));
    }

    SECTION("Exit") {
      tap(":enter");
      tap("ctrl");
      tap("d");
      REQUIRE(ctx.shouldStop());
    }
  }
}

TEST_CASE("Screen taps", "[yaft][ui]") {
  auto ctx = TestContext::make();

  int fds[2];
  REQUIRE(pipe(fds) == 0);

  auto term = std::make_unique<terminal_t>();
  REQUIRE(term_init(term.get(), 1872, 1872));
  term->fd = fds[1];
  term->mode |= MODE_MOUSE;

  const bool isLandscape = GENERATE(false, true);
  ctx.pumpWidget(Screen(term.get(), isLandscape, 0));
  auto screen = ctx.findByType<Screen>();

  const auto width = isLandscape ? 1872 : 1404;
  const auto height = isLandscape ? 1404 : 1872;

  // The reported cell for a tap at pixel x, y as the reader sees the text.
  const auto tapCell = [&](int x, int y) {
    const auto fx = float(x) / float(width);
    const auto fy = float(y) / float(height);
    ctx.tap(screen, isLandscape ? Offset{ 1 - fy, fx } : Offset{ fx, fy });

    // Unsigned, as columns past 94 are sent as bytes above 127.
    std::array<unsigned char, 12> buf{};
    REQUIRE(read(fds[0], buf.data(), buf.size()) == buf.size());
    CHECK(buf[4] == buf[10]);
    CHECK(buf[5] == buf[11]);
    return std::pair{ buf[4] - 33, buf[5] - 33 };
  };

  const auto left = term->marginLeft;
  const auto top = term->marginTop;
  for (const int row : { 0, 1, 20 }) {
    const auto y = top + row * CELL_HEIGHT;
    const auto x = left + 36 * CELL_WIDTH;
    CHECK(tapCell(x + 4, y + 4) == std::pair{ 36, row });
    CHECK(tapCell(x + 12, y + CELL_HEIGHT - 4) == std::pair{ 36, row });
  }

  // Taps in the margin belong to the nearest cell.
  CHECK(tapCell(2, 2) == std::pair{ 0, 0 });
  CHECK(tapCell(width - 4, height - 4) ==
        std::pair{ term->cols - 1, term->lines - 1 });

  term_die(term.get());
  close(fds[0]);
  close(fds[1]);
}

TEST_CASE("Mouse modes", "[yaft]") {
  auto term = std::make_unique<terminal_t>();
  REQUIRE(term_init(term.get(), 1872, 1872));
  const auto send = [&](std::string_view s) {
    parse(term.get(), reinterpret_cast<const uint8_t*>(s.data()), s.size());
  };
  for (const std::string mode : { "1000", "1002", "1003" }) {
    CHECK((term->mode & ALL_MOUSE_MODES) == 0);
    send("\x1b[?" + mode + "h");
    CHECK((term->mode & ALL_MOUSE_MODES) != 0);
    send("\x1b[?" + mode + "l");
  }
  CHECK((term->mode & ALL_MOUSE_MODES) == 0);
  term_die(term.get());
}

TEST_CASE("Colored text is solid", "[yaft][ui]") {
  auto ctx = TestContext::make();

  auto term = std::make_unique<terminal_t>();
  REQUIRE(term_init(term.get(), 1872, 1872));
  const int fd = open("/dev/null", O_WRONLY);
  REQUIRE(fd != -1);
  term->fd = fd;

  // The same letter as normal, green, dark gray and 256-color gray text.
  const std::string_view text = "A\x1b[32mA\x1b[90mA\x1b[38;5;244mA";
  parse(term.get(), reinterpret_cast<const uint8_t*>(text.data()), text.size());
  ctx.pumpWidget(Screen(term.get(), /* isLandscape */ false, 0));

  const auto cell = [&](int col) {
    const rmlib::Point start{ term->marginLeft + col * CELL_WIDTH,
                              term->marginTop };
    return ctx.getFramebuffer().canvas.subCanvas(
      { start, start + rmlib::Point{ CELL_WIDTH - 1, CELL_HEIGHT - 1 } });
  };
  CHECK_FALSE(cell(0).compare(cell(10)));
  CHECK(cell(1).compare(cell(0)));
  CHECK(cell(2).compare(cell(0)));
  CHECK(cell(3).compare(cell(0)));

  term_die(term.get());
  close(fd);
}

TEST_CASE("inotify", "[yaft][ui]") {
  TemporaryDirectory tmp;
  setenv("HOME", tmp.dir.c_str(), 1);
  setenv("XDG_CONFIG_HOME", "", 1);

  std::string program = CAT_EXE;
  std::vector<char*> args = { program.data(), nullptr };

  auto ctx = TestContext::make();
  ctx.pumpWidget(Yaft(args.front(), args.data(), getConfigPath()));

  auto yaft = ctx.findByType<Yaft>();
  REQUIRE_THAT(yaft, ctx.matchesGolden("yaft-new.png"));

  std::ofstream cfgOfs(tmp.dir / ".config" / "yaft" / "config.toml");
  cfgOfs << "rotation = \"inverted\"";
  cfgOfs.close();

  ctx.pump(std::chrono::milliseconds(100));
  REQUIRE_THAT(yaft, ctx.matchesGolden("yaft-inverted.png"));
}
