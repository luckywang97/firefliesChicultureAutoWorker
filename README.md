# firefliesChicultureAutoWorker

![Location](https://img.shields.io/badge/Made_by_🇭🇰-Behind_the_GFW-red)
![FK GFW](https://img.shields.io/badge/F**K_GFW-FURIOUS_about_the_network_latency-black)

![VS Code](https://img.shields.io/badge/IDE-VS%20Code-007ACC)
![Antigravity](https://img.shields.io/badge/IDE-Google_Antigravity-202124)
![AI Assisted](https://img.shields.io/badge/Claude-Opus_Assisted-D97757?logo=anthropic&logoColor=white)

![C](https://img.shields.io/badge/C-11-A8B9CC?logo=c&logoColor=white)
![CMake](https://img.shields.io/badge/CMake-≥3.14-064F8C?logo=cmake&logoColor=white)
![libcurl](https://img.shields.io/badge/libcurl-TLS-073551?logo=curl&logoColor=white)
![TUI](https://img.shields.io/badge/UI-Terminal_(TUI)-4EAA25?logo=gnometerminal&logoColor=white)

![macOS](https://img.shields.io/badge/macOS-Universal-000000?logo=apple&logoColor=white)
![Windows](https://img.shields.io/badge/Windows-x86_64-0078D4?logo=microsoft&logoColor=white)
![Linux](https://img.shields.io/badge/Linux-x86_64-FCC624?logo=linux&logoColor=white)

專為篇篇流螢（Fireflies Chiculture）平台設計的自動化答題工具。整個介面為**終端機全螢幕文字介面（TUI）**——不需瀏覽器、不需網頁伺服器、不需前端建置。

---

## 系統需求

- CMake ≥ 3.14
- libcurl（含 TLS）
  - macOS：`brew install curl`
  - Linux：`apt install libcurl4-openssl-dev`
  - Windows：vcpkg（`vcpkg install "curl[ssl]:x64-windows-static"`）
- cJSON 由 CMake FetchContent 自動取得，無需手動安裝。

---

## 安裝與建置

```bash
# 1. 克隆專案
git clone https://github.com/132DC5B/firefliesChicultureAutoWorker.git
cd firefliesChicultureAutoWorker

# 2. 設定並建置（Release）
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release

# 3. 執行（須在互動式終端機中執行）
./build/firefliesChicultureAutoWorker
```

> 程式需要互動式終端機（TTY）。若 stdin／stdout 非終端機（例如被重新導向），程式會直接結束並提示。

---

## 使用方法

啟動後即進入全螢幕文字介面。所有操作均以鍵盤完成：

| 按鍵 | 功能 |
| --- | --- |
| `Tab` / `Shift+Tab` | 在各區塊之間切換焦點（學生帳戶、管理員帳戶、選項、月曆） |
| `↑` / `↓` | 移動焦點；焦點在月曆時上下移動一週 |
| `←` / `→` | 焦點在月曆時左右移動一天 |
| `Enter` / `Space` | 啟動目前焦點：登入、切換選項、或選取日期 |
| `<` / `>`（或 `PgUp`/`PgDn`） | 焦點在月曆時切換月份 |
| `a` / `c` | 焦點在月曆時：全選當月平日 / 清空所選 |
| `d` | 焦點在帳戶時：登出該帳戶 |
| `r` | 執行所選測驗 |
| `q` / `Esc` | 離開程式 |

操作流程：

1. **登入學生帳號** — 將焦點移到「Student」，按 `Enter` 開啟登入視窗，輸入 Email 與密碼（`Tab` 切換欄位，`Enter` 送出）。
2. **（選填）登入管理員帳號** — 若要啟用滿分模式，額外登入具管理員權限的帳號，用於取得正確答案。
3. **設定選項**
   - **Auto-submit extra reading** — 預設開啟，自動提交延伸閱讀部分。
   - **Use admin answers for full marks** — 開啟時使用正確答案（滿分），須先登入管理員帳號；關閉時隨機作答。
4. **選擇日期** — 將焦點移到月曆，用方向鍵移動游標，`Space` 選取／取消（週末無法選取）。
5. **執行** — 按 `r` 開始。程式會逐一完成所選日期的測驗並顯示進度；完成後清空所選日期。

登入後的 Session 憑證會保存到使用者家目錄／AppData 下的 `~/.firefliesChicultureAutoWorker.json`，下次啟動時自動驗證沿用。

---

## 專案結構

```
.
├── main.c           # 入口點：curl 初始化 → tui_run() → 收尾
├── app.h            # 共用型別與函式宣告
├── terminal.c/.h    # 跨平台終端機層（raw mode、按鍵、尺寸、輸出）
├── tui.c            # 全螢幕文字介面（狀態機、月曆、登入視窗、執行畫面）
├── config.c         # Session 憑證持久化（JSON 設定檔，取代瀏覽器 localStorage）
├── app_auth.c       # 登入 / 憑證驗證
├── app_quiz.c       # 題目獲取 / 答案提交 / 延伸閱讀
├── app_auto.c       # 自動答題流程（滿分 / 隨機）+ option 位元封裝
├── app_http.c       # 共用 HTTP 請求工具（libcurl）
├── CMakeLists.txt   # CMake 建置設定
└── .github/workflows/
    └── main.yml     # GitHub Actions 多平台建置
```

---

## CI/CD

透過 GitHub Actions（push / PR / 手動 `workflow_dispatch`）自動為三個平台建置產物：

- `App-Linux-amd64`
- `App-Windows-amd64`
- `App-macOS-universal`

建置完成後可從 Actions 頁面下載產物（保留 7 天）。

---

## 免責聲明

本專案僅供學習目的——用於研究 C 跨平台網路請求、終端機 UI 與後端整合。開發者不鼓勵任何惡意作弊、分數操控或違反平台服務條款的行為。請謹慎使用，風險自負。
