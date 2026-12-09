#include "ui/ConsoleUI.hpp"
#include <iostream>

#ifdef _WIN32
  #include <io.h>
  #include <windows.h>
#else
  #include <unistd.h>
#endif

// TODO(Thịnh): Complete ConsoleUI raw input + ANSI redraw on Linux & Windows
// so incoming messages never break the user's partially typed input line.

ConsoleUI::ConsoleUI() {
#ifdef _WIN32
  interactive_ = (_isatty(_fileno(stdin)) != 0);
  // TODO(Thịnh): SetConsoleOutputCP(CP_UTF8) and enable ENABLE_VIRTUAL_TERMINAL_PROCESSING
#else
  interactive_ = (::isatty(STDIN_FILENO) != 0);
#endif
}

bool ConsoleUI::isInteractive() const noexcept { return interactive_; }

void ConsoleUI::showPrompt() {
  std::lock_guard<std::mutex> lock(uiMutex_);
  std::cout << "> " << inputBuffer_ << std::flush;
}

void ConsoleUI::printLine(const std::string &line) {
  std::lock_guard<std::mutex> lock(uiMutex_);
  if (interactive_) {
    std::cout << "\r\033[K" << line << '\n' << "> " << inputBuffer_
              << std::flush;
  } else {
    std::cout << line << '\n' << std::flush;
  }
}

void ConsoleUI::printSubmittedLine(const std::string &formattedLine) {
  std::lock_guard<std::mutex> lock(uiMutex_);
  if (interactive_) {
    std::cout << "\r\033[K" << formattedLine << '\n' << "> " << inputBuffer_
              << std::flush;
  } else {
    std::cout << formattedLine << '\n' << std::flush;
  }
}

bool ConsoleUI::readLine(std::string &outLine,
                         const std::atomic<bool> &running) {
  // TODO(Thịnh):
  // - If !interactive_: use std::getline(std::cin, outLine) (check running)
  // - On POSIX TTY: RAII termios ~(ICANON | ECHO), poll(STDIN_FILENO, 50ms),
  //   handle '\n'/'\r', UTF-8 Backspace, ESC sequences, Ctrl+D, and running == false.
  // - On Windows TTY: _kbhit() + _getwch(), convert UTF-16 wchar_t (incl. surrogates)
  //   to UTF-8 via WideCharToMultiByte, handle Backspace, Ctrl+C/D, running == false.
  outLine.clear();
  if (!running.load())
    return false;
  return static_cast<bool>(std::getline(std::cin, outLine));
}
