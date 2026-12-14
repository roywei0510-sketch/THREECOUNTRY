# 虎牢關・無雙呂布 (Hulao Pass: Peerless Lü Bu)

原創三國題材 3D 第三人稱一騎當千動作遊戲（C 語言開發，目標 1920×1080 @ 60 FPS，單一 `.exe` 執行檔）。

## Git 分支與四人分工說明

- **`main`**：穩定發布分支（僅合併已測試通過的 `dev` 版本，用於最終單一 `.exe` 與 1080P 戰鬥展示影片繳交）。
- **`dev`**：小組整合測試分支（所有組員開發完後發 Pull Request 合併至此進行整合測試）。

| 組員 | 分支名稱 | 負責檔案 | 開發內容 |
| :--- | :--- | :--- | :--- |
| 組員 1 | `feat/engine-core` | `src/main.c`, `src/engine.c`, `CMakeLists.txt`, `build.bat` | Win32 1920×1080 視窗與 60 FPS 主迴圈、OpenGL 管線、物件池與 Instanced Rendering、背部追蹤攝影機、單一 `.exe` 打包與 1080P 影片輸出 |
| 組員 2 | `feat/character-scene` | `src/character_lubu.c`, `src/scene_fortress.c` | 呂布 3D 造型（黑金重甲、紅披風、雙雉雞翎、方天畫戟）與戰鬥動畫；虎牢關城池場景（夕陽、紅城門、城牆、軍旗、秋楓、石板地、光影/陰影、落葉與煙霧） |
| 組員 3 | `feat/combat-vfx` | `src/combat_vfx.c` | 100～200 名敵兵包圍 AI、WASD 與左右鍵連擊、震飛/翻滾/倒地物理、攻擊停頓與震動、金色刀光/光軌/火花/衝擊波、右鍵大絕「炎爆」（慢動作＋運鏡）、自動展示 AI |
| 組員 4 | `feat/ui-audio` | `src/ui_audio.c` | 繁體中文黑紅金戰爭 HUD（左上角遊戲名稱、右側大型金色連擊數字、模式提示）；戰鼓、揮舞、命中、爆炸、落地音效合成與內嵌播放 |

## 協作流程

1. 切換到自己的分支（例如組員 1）：
   ```bash
   git checkout feat/engine-core
   ```
2. 開發前先同步最新 `dev`：
   ```bash
   git fetch origin
   git merge dev
   ```
3. 盡量只修改自己負責的 `.c` 檔案；若需修改 `include/` 共用標頭檔，請先在小組群組通知大家。
4. 功能完成後 push 到遠端並發 Pull Request 合併進 `dev`。

## 編譯方式（MinGW-W64 GCC）

執行根目錄的 `build.bat`：
```bat
build.bat
```
或使用 CMake + Ninja：
```bash
cmake -B build -G Ninja
cmake --build build
```
