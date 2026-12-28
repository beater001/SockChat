#include "ui/ConsoleUI.hpp"
#include <chrono>
#include <iostream>
#include <thread>

#ifdef _WIN32
  #include <conio.h>
  #include <io.h>
  #include <windows.h>
  #ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
    #define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
  #endif
#else
  #include <cerrno>
  #include <poll.h>
  #include <termios.h>
  #include <unistd.h>
#endif

namespace {

// Xóa trọn vẹn 1 ký tự UTF-8 ở cuối chuỗi (hỗ trợ gõ tiếng Việt có dấu / emoji).
// Giải thích dễ hiểu:
// - Ký tự tiếng Anh (ASCII) chỉ chiếm 1 byte.
// - Ký tự tiếng Việt (như 'ị', 'ă', 'đ') chiếm 2 đến 3 byte trong chuẩn UTF-8.
// - Các byte nối tiếp (continuation byte) luôn có 2 bit đầu là "10" -> (byte & 0xC0) == 0x80.
// Vì vậy khi bấm Backspace, ta lùi và xóa từng byte cho tới khi xóa luôn byte mở đầu của ký tự đó.
bool popLastUtf8Char(std::string &buf) {
  if (buf.empty()) {
    return false;
  }
  while (!buf.empty()) {
    const auto lastByte = static_cast<unsigned char>(buf.back());
    buf.pop_back();
    if ((lastByte & 0xC0) != 0x80) {
      break; // Đã xóa tới byte mở đầu của ký tự UTF-8 -> dừng lại
    }
  }
  return true;
}

#ifdef _WIN32
// Chuyển chuỗi UTF-16 (wchar_t của Windows) sang UTF-8 (std::string dùng trong project).
std::string wideToUtf8(const wchar_t *wstr, int wlen) {
  if (wlen <= 0) {
    return {};
  }
  const int needed =
      ::WideCharToMultiByte(CP_UTF8, 0, wstr, wlen, nullptr, 0, nullptr, nullptr);
  if (needed <= 0) {
    return {};
  }
  std::string out(static_cast<std::size_t>(needed), '\0');
  ::WideCharToMultiByte(CP_UTF8, 0, wstr, wlen, &out[0], needed, nullptr, nullptr);
  return out;
}
#else
// Xác định tổng số byte của 1 ký tự UTF-8 dựa vào byte đầu tiên (trên Linux).
int utf8SeqLength(unsigned char lead) {
  if ((lead & 0x80) == 0x00)
    return 1; // 0xxxxxxx (ASCII)
  if ((lead & 0xE0) == 0xC0)
    return 2; // 110xxxxx
  if ((lead & 0xF0) == 0xE0)
    return 3; // 1110xxxx (đa số chữ tiếng Việt có dấu nằm ở đây)
  if ((lead & 0xF8) == 0xF0)
    return 4; // 11110xxx (emoji)
  return 1;
}

// Đọc và bỏ qua phần đuôi của chuỗi phím đặc biệt trên Linux (ví dụ phím mũi tên: ESC [ A).
void swallowEscapeSequence() {
  pollfd pfd{};
  pfd.fd = STDIN_FILENO;
  pfd.events = POLLIN;

  if (::poll(&pfd, 1, 10) <= 0) {
    return; // Người dùng chỉ bấm phím ESC đơn lẻ
  }

  unsigned char nextCh = 0;
  if (::read(STDIN_FILENO, &nextCh, 1) <= 0) {
    return;
  }

  // Chuỗi điều khiển thường có dạng: ESC [ ... <ký tự kết thúc 0x40..0x7E>
  // hoặc ESC O <ký tự>
  if (nextCh == '[' || nextCh == 'O') {
    while (::poll(&pfd, 1, 10) > 0) {
      unsigned char seqCh = 0;
      if (::read(STDIN_FILENO, &seqCh, 1) <= 0) {
        break;
      }
      if (seqCh >= 0x40 && seqCh <= 0x7E) {
        break; // Đã đọc hết mã phím mũi tên / Home / End / Delete
      }
    }
  }
}
#endif

} // namespace

struct ConsoleUI::PlatformState {
#ifdef _WIN32
  UINT savedOutCp = 0;
  UINT savedInCp = 0;
  bool cpSaved = false;
  HANDLE hOut = INVALID_HANDLE_VALUE;
  DWORD savedOutMode = 0;
  bool modeSaved = false;

  ~PlatformState() {
    if (modeSaved && hOut != INVALID_HANDLE_VALUE && hOut != nullptr) {
      ::SetConsoleMode(hOut, savedOutMode);
    }
    if (cpSaved) {
      ::SetConsoleOutputCP(savedOutCp);
      ::SetConsoleCP(savedInCp);
    }
  }
#else
  termios oldAttr{};
  bool rawActive = false;

  ~PlatformState() {
    if (rawActive) {
      ::tcsetattr(STDIN_FILENO, TCSANOW, &oldAttr);
    }
  }
#endif
};

ConsoleUI::ConsoleUI() : platformState_(std::make_unique<PlatformState>()) {
#ifdef _WIN32
  interactive_ =
      (_isatty(_fileno(stdin)) != 0) && (_isatty(_fileno(stdout)) != 0);

  if (interactive_) {
    HANDLE hOut = ::GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (hOut == INVALID_HANDLE_VALUE || hOut == nullptr ||
        !::GetConsoleMode(hOut, &mode)) {
      interactive_ = false;
      return;
    }

    platformState_->savedOutCp = ::GetConsoleOutputCP();
    platformState_->savedInCp = ::GetConsoleCP();
    platformState_->cpSaved = true;
    ::SetConsoleOutputCP(CP_UTF8);
    ::SetConsoleCP(CP_UTF8);

    platformState_->hOut = hOut;
    platformState_->savedOutMode = mode;
    platformState_->modeSaved = true;
    ::SetConsoleMode(hOut, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
  }
#else
  interactive_ =
      (::isatty(STDIN_FILENO) != 0) && (::isatty(STDOUT_FILENO) != 0);
  if (interactive_) {
    if (::tcgetattr(STDIN_FILENO, &platformState_->oldAttr) == 0) {
      termios raw = platformState_->oldAttr;
      raw.c_lflag &= static_cast<tcflag_t>(~(ICANON | ECHO));
      raw.c_cc[VMIN] = 1;
      raw.c_cc[VTIME] = 0;
      if (::tcsetattr(STDIN_FILENO, TCSANOW, &raw) == 0) {
        platformState_->rawActive = true;
      }
    }
  }
#endif
}

ConsoleUI::~ConsoleUI() = default;

bool ConsoleUI::isInteractive() const noexcept { return interactive_; }

void ConsoleUI::showPrompt() {
  std::lock_guard<std::mutex> lock(uiMutex_);
  if (interactive_) {
    // "\r" đưa con trỏ về đầu dòng, "\033[K" xóa sạch dòng hiện tại rồi in lại "> "
    std::cout << "\r\033[K> " << inputBuffer_ << std::flush;
  }
}

void ConsoleUI::printLine(const std::string &line) {
  std::lock_guard<std::mutex> lock(uiMutex_);
  if (interactive_) {
    // Kỹ thuật giữ nguyên chữ đang gõ dở khi có tin nhắn từ luồng khác nhảy vào:
    // 1. "\r\033[K": Xóa tạm dòng "> <chữ đang gõ dở>" trên màn hình.
    // 2. In dòng tin nhắn/thông báo mới + xuống dòng '\n'.
    // 3. Vẽ lại "> " cùng toàn bộ chữ đang gõ dở trong inputBuffer_.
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
  outLine.clear();
  if (!running.load()) {
    return false;
  }

  // Trường hợp 1: Non-TTY (chạy bằng script / ctest pipe dữ liệu vào stdin)
  if (!interactive_) {
    if (!std::getline(std::cin, outLine)) {
      return false;
    }
    // Cắt ký tự '\r' thừa nếu input lấy từ file CRLF trên Windows
    if (!outLine.empty() && outLine.back() == '\r') {
      outLine.pop_back();
    }
    if (!running.load()) {
      outLine.clear();
      return false;
    }
    return true;
  }

#ifdef _WIN32
  // Trường hợp 2: Cửa sổ Console tương tác trên Windows
  while (running.load()) {
    // Không gọi _getwch() chặn cứng ngay từ đầu để vòng lặp vẫn kiểm tra được
    // biến `running` mỗi 20ms (giúp thoát mượt khi bấm Ctrl+C).
    if (!_kbhit()) {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
      continue;
    }

    const wint_t wch = _getwch();
    if (wch == WEOF) {
      return false;
    }

    // Phím mũi tên / F1..F12 / Delete trên Windows trả về 2 mã liên tiếp:
    // mã đầu là 0 hoặc 0xE0, và mã quét thứ 2 nằm sẵn ngay trong bộ đệm (_kbhit() != 0).
    // (Kiểm tra kèm _kbhit() ở 0xE0 để không nuốt nhầm chữ tiếng Việt 'à' có mã U+00E0).
    if (wch == 0 || (wch == 0xE0 && _kbhit())) {
      if (_kbhit()) {
        (void)_getwch();
      }
      continue;
    }

    // Ctrl+C (3) hoặc Ctrl+D (4) -> kết thúc nhập liệu để thoát sạch
    if (wch == 3 || wch == 4) {
      std::lock_guard<std::mutex> lock(uiMutex_);
      inputBuffer_.clear();
      std::cout << "\r\033[K\n" << std::flush;
      return false;
    }

    // Phím Enter ('\r' hoặc '\n') -> chốt câu lệnh vừa gõ
    if (wch == L'\r' || wch == L'\n') {
      std::lock_guard<std::mutex> lock(uiMutex_);
      outLine = std::move(inputBuffer_);
      inputBuffer_.clear();
      // Xóa dòng nháp "> ..." hiện tại; hàm xử lý lệnh hoặc printSubmittedLine()
      // sẽ chịu trách nhiệm in kết quả và vẽ lại dấu nhắc "> " mới.
      std::cout << "\r\033[K" << std::flush;
      return true;
    }

    // Phím Backspace (8 hoặc 127) -> xóa 1 ký tự UTF-8 cuối cùng và vẽ lại dòng gõ
    if (wch == L'\b' || wch == 8 || wch == 127) {
      std::lock_guard<std::mutex> lock(uiMutex_);
      if (popLastUtf8Char(inputBuffer_)) {
        std::cout << "\r\033[K> " << inputBuffer_ << std::flush;
      }
      continue;
    }

    // Bỏ qua các ký tự điều khiển không in được khác (< 32)
    if (wch < 32) {
      continue;
    }

    // Chuyển ký tự UTF-16 vừa gõ sang UTF-8 (xử lý cả cặp surrogate của Emoji)
    std::string utf8Char;
    if (wch >= 0xD800 && wch <= 0xDBFF) {
      // High surrogate -> đọc thêm low surrogate đi kèm
      const wint_t low = _getwch();
      if (low >= 0xDC00 && low <= 0xDFFF) {
        const wchar_t pair[2] = {static_cast<wchar_t>(wch),
                                 static_cast<wchar_t>(low)};
        utf8Char = wideToUtf8(pair, 2);
      }
    } else {
      const wchar_t single = static_cast<wchar_t>(wch);
      utf8Char = wideToUtf8(&single, 1);
    }

    if (!utf8Char.empty()) {
      std::lock_guard<std::mutex> lock(uiMutex_);
      if (inputBuffer_.size() + utf8Char.size() <= kMaxInputBufferBytes) {
        inputBuffer_ += utf8Char;
        std::cout << utf8Char << std::flush;
      }
    }
  }
  return false;

#else
  // Trường hợp 3: Terminal tương tác trên Linux / macOS (POSIX)
  // Raw termios mode được giữ xuyên suốt vòng đời ConsoleUI qua platformState_.
  while (running.load()) {
    pollfd pfd{};
    pfd.fd = STDIN_FILENO;
    pfd.events = POLLIN;

    // Chờ tối đa 50ms mỗi nhịp để kịp phát hiện khi `running` chuyển sang false
    const int rc = ::poll(&pfd, 1, 50);
    if (rc == 0) {
      continue;
    }
    if (rc < 0) {
      if (errno == EINTR) {
        continue;
      }
      return false;
    }

    unsigned char ch = 0;
    const ssize_t n = ::read(STDIN_FILENO, &ch, 1);
    if (n <= 0) {
      return false;
    }

    // Phím Enter
    if (ch == '\n' || ch == '\r') {
      std::lock_guard<std::mutex> lock(uiMutex_);
      outLine = std::move(inputBuffer_);
      inputBuffer_.clear();
      std::cout << "\r\033[K" << std::flush;
      return true;
    }

    // Ctrl+D (EOF trên Linux)
    if (ch == 4) {
      std::lock_guard<std::mutex> lock(uiMutex_);
      inputBuffer_.clear();
      std::cout << "\r\033[K\n" << std::flush;
      return false;
    }

    // Phím Backspace (trên Linux thường gửi mã 127 hoặc '\b')
    if (ch == 127 || ch == '\b') {
      std::lock_guard<std::mutex> lock(uiMutex_);
      if (popLastUtf8Char(inputBuffer_)) {
        std::cout << "\r\033[K> " << inputBuffer_ << std::flush;
      }
      continue;
    }

    // Chuỗi phím điều khiển bắt đầu bằng ESC (27), ví dụ phím mũi tên
    if (ch == 27) {
      swallowEscapeSequence();
      continue;
    }

    // Bỏ qua ký tự điều khiển khác (< 32)
    if (ch < 32) {
      continue;
    }

    // Đọc trọn vẹn các byte còn lại của ký tự UTF-8 (nếu là chữ có dấu nhiều byte)
    const int seqLen = utf8SeqLength(ch);
    std::string utf8Char(1, static_cast<char>(ch));
    for (int i = 1; i < seqLen; ++i) {
      if (::poll(&pfd, 1, 10) <= 0) {
        break;
      }
      unsigned char cont = 0;
      if (::read(STDIN_FILENO, &cont, 1) <= 0) {
        break;
      }
      utf8Char.push_back(static_cast<char>(cont));
    }

    {
      std::lock_guard<std::mutex> lock(uiMutex_);
      if (inputBuffer_.size() + utf8Char.size() <= kMaxInputBufferBytes) {
        inputBuffer_ += utf8Char;
        std::cout << utf8Char << std::flush;
      }
    }
  }
  return false;
#endif
}
