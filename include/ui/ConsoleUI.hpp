#pragma once
#include <atomic>
#include <cstddef>
#include <memory>
#include <mutex>
#include <string>

// Thread-safe console interface preserving the user's partially typed input
// line when background threads print chat messages or notices:
//   \r\033[K<incoming line>\n> <preserved inputBuffer_>
//
// - Linux/POSIX TTY: raw mode via termios (~(ICANON | ECHO)) + poll(50ms),
//   UTF-8-aware backspace, and arrow escape-sequence filtering.
// - Windows TTY: SetConsoleOutputCP(CP_UTF8), ENABLE_VIRTUAL_TERMINAL_PROCESSING,
//   _kbhit() + _getwch() converted from UTF-16 to UTF-8.
// - Non-TTY (piped stdin for automated tests): falls back cleanly to std::getline.
class ConsoleUI {
public:
  ConsoleUI();
  ~ConsoleUI();

  ConsoleUI(const ConsoleUI &) = delete;
  ConsoleUI &operator=(const ConsoleUI &) = delete;

  bool isInteractive() const noexcept;

  // Displays "> " plus any buffered characters under uiMutex_.
  void showPrompt();

  // Atomically erases the current input line ("\r\033[K"), prints `line`, and
  // redraws "> " + current inputBuffer_ (if interactive TTY).
  void printLine(const std::string &line);

  // Prints a formatted sent message (e.g. "[Quan] hello") right after Enter is
  // pressed in readLine(), followed by a fresh "> " prompt.
  void printSubmittedLine(const std::string &formattedLine);

  // Reads one complete line of user input into `outLine` (without trailing newline).
  // Returns true on submitted line, or false on EOF (Ctrl+D / stream end) or
  // when `running` becomes false (e.g. SIGINT / /quit).
  bool readLine(std::string &outLine, const std::atomic<bool> &running);

private:
  struct PlatformState;
  static constexpr std::size_t kMaxInputBufferBytes = 65535;

  std::mutex uiMutex_;
  std::string inputBuffer_;
  bool interactive_ = false;
  std::unique_ptr<PlatformState> platformState_;
};
