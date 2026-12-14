# 各分支專用 AI 開發提示詞（`PROMPTS.md`）

請組員先 `git checkout` 切換到自己負責的分支，再把對應區塊的提示詞複製給 AI 執行。

---

## 1. `feat/engine-core`（組員 1：引擎核心與渲染輸出）

```text
你現在正在開發《赤霞關・破城之戰》的 `feat/engine-core` 分支，請先閱讀專案根目錄的 `AGENTS.md` 與 `include/` 下的所有標頭檔。

【負責範圍（僅限修改以下檔案）】
- `src/main.c`、`src/engine.c`、`build.bat`、`CMakeLists.txt`（可視需要新增內部引擎工具 `.c/.h`，但不得修改其他組員的 `.c` 檔）。

【實作任務】
1. 使用 Win32 API + OpenGL 3.3 Core 建立 1920×1080 視窗與穩定 60 FPS 固定步長主迴圈，支援 `time_scale`（慢動作）控制。
2. 實作共用 OpenGL 渲染底座與擴充函式載入器：包含 Shader 編譯工具、基礎幾何體網格（立方體、圓柱、球體、平面）、Instanced Rendering 批次渲染介面、方向光陰影（Shadow Mapping）、夕陽大氣霧與 Rim Light 邊緣光、以及 HDR Bloom 發光後製。
3. 實作背部追蹤攝影機（含平滑跟隨、`zoom_offset` 拉近與 `shake_intensity` 螢幕震動）以及鍵盤滑鼠輸入擷取（`WASD`、滑鼠左鍵、滑鼠右鍵、切換手動／自動展示模式快捷鍵）。
4. 實作 1080P 60 FPS 戰鬥展示影片輸出功能（例如透過 Windows Media Foundation `IMFSinkWriter` 直接輸出 `.mp4` 影片），並確保最終透過 `build.bat` 編譯成單一 `build\ChixiaPass.exe`。

【完成標準】
- 保持 `engine_init`、`engine_run`、`engine_shutdown` 與其他模組的呼叫介面相容。
- 執行 `build.bat` 必須零錯誤、零警告成功建置 `build\ChixiaPass.exe`。
```

---

## 2. `feat/character-scene`（組員 2：呂布角色與赤霞關場景）

```text
你現在正在開發《赤霞關・破城之戰》的 `feat/character-scene` 分支，請先閱讀專案根目錄的 `AGENTS.md` 與 `include/game_types.h`、`include/character.h`、`include/scene.h`。

【負責範圍（僅限修改以下檔案）】
- `src/character_lubu.c`
- `src/scene_fortress.c`

【實作任務】
1. 在 `src/character_lubu.c` 中以 3D 層級關節與程式化幾何造型建構主角「呂布」：
   - 外觀：黑金重甲、背後隨動作與風力擺動的紅色披風、頭戴雙長雉雞翎、手持方天畫戟。
   - 動畫：根據 `PlayerState->action`（`PLAYER_IDLE`、`PLAYER_RUN`、`PLAYER_ATTACK_1`、`PLAYER_ATTACK_2`、`PLAYER_ATTACK_3`、`PLAYER_ULTIMATE_INFERNO`）與 `action_timer` 實作流暢的全身與武器關鍵幀插值動畫。
2. 在 `src/scene_fortress.c` 中建構大型中國古代城池戰場「赤霞關」：
   - 場景物件：漸層夕陽天空、大型紅色城門、古代磚石城牆與箭樓、隨風飄動軍旗、秋季紅黃楓樹、含紋理細節的石板戰場地面。
   - 環境特效：動態光影與陰影配合、使用物件池與批次渲染實作的空中飄落楓葉與戰場煙霧粒子。

【完成標準】
- 嚴格實作 `character.h` 與 `scene.h` 定義的所有函式，主迴圈內不得動態配置記憶體。
- 執行 `build.bat` 必須零錯誤、零警告編譯通過。
```

---

## 3. `feat/combat-vfx`（組員 3：百人戰鬥與技能特效）

```text
你現在正在開發《赤霞關・破城之戰》的 `feat/combat-vfx` 分支，請先閱讀專案根目錄的 `AGENTS.md` 與 `include/game_types.h`、`include/combat.h`、`include/ui_audio.h`。

【負責範圍（僅限修改以下檔案）】
- `src/combat_vfx.c`

【實作任務】
1. 百人敵兵系統（`GameState->enemies[MAX_ENEMIES]` 物件池）：
   - 場上同時維持 100～200 名敵方士兵，實作主動包圍玩家的尋路與群體推擠分離（避免所有士兵重疊在同一座標）。
   - 完整實作敵兵狀態機：`ENEMY_ALIVE` → 受擊後進入 `ENEMY_KNOCKBACK`（震飛）→ `ENEMY_TUMBLE`（空中翻滾）→ `ENEMY_DOWN`（倒地與起身或陣亡 `ENEMY_DEAD`）。
2. 玩家戰鬥與雙模式控制：
   - 支援手動模式（`WASD` 移動、滑鼠左鍵大範圍多段連續攻擊、滑鼠右鍵施放「炎爆」大絕招）與自動戰鬥展示模式（`GAME_MODE_AUTO_DEMO`，自動鎖定密集敵群突進連擊並在適當集氣後施放炎爆）。
   - 加入打擊感機制：命中時觸發短暫攻擊停頓（`combat.hitstop_timer`）、攝影機震動（`camera.shake_intensity`）、連擊累計（`combat.combo_count`）並呼叫 `ui_audio_play_sfx()` 播放音效。
3. 技能特效與大絕招演出：
   - 普通攻擊產生方天畫戟金色弧形刀光、光軌、命中火花與地面衝擊波（使用粒子物件池＋批次渲染）。
   - 施放「炎爆」時，設定 `camera.zoom_offset` 拉近角色並降低 `combat.time_scale` 製造短暫慢動作電影運鏡，同時爆發巨大火焰衝擊波震飛周圍大量士兵。

【完成標準】
- 嚴格使用 `combat.h` 介面，100～200 兵與所有粒子須全數走預配置物件池。
- 執行 `build.bat` 必須零錯誤、零警告編譯通過。
```

---

## 4. `feat/ui-audio`（組員 4：繁中介面與戰場音效）

```text
你現在正在開發《赤霞關・破城之戰》的 `feat/ui-audio` 分支，請先閱讀專案根目錄的 `AGENTS.md` 與 `include/game_types.h`、`include/ui_audio.h`。

【負責範圍（僅限修改以下檔案）】
- `src/ui_audio.c`

【實作任務】
1. 繁體中文古代戰爭風格 HUD（黑、紅、金配色）：
   - 左上角顯示遊戲名稱「赤霞關・破城之戰」、呂布生命條、無雙／炎爆能量條與目前模式（手動遊玩／自動展示）。
   - 右側顯示大型金色連擊數字（`GameState->combat.combo_count`），連擊增加時帶有放大跳動動畫。
   - 建議使用 Windows GDI（`CreateDIBSection` + `DrawTextW`）在初始化時將繁體中文字串與數字預先繪製成 OpenGL 貼圖，確保單一 `.exe` 無外部字型檔依賴也能正常顯示。
2. 程式化戰場音效系統：
   - 在 `ui_audio_init()` 使用 C 語言數學合成並快取 5 種內嵌 PCM 音效緩衝區：`SFX_WAR_DRUM`（低沉戰鼓）、`SFX_SLASH`（方天畫戟破風揮舞）、`SFX_HIT`（重擊命中）、`SFX_EXPLOSION`（炎爆大爆炸）、`SFX_BODY_FALL`（士兵倒地）。
   - 透過 WinMM（`waveOut` 或記憶體播放）實作支援多聲道同時混音／不卡頓的 `ui_audio_play_sfx(SoundEffectId sfx)`，並在 `ui_audio_shutdown()` 安全釋放音訊裝置。

【完成標準】
- 嚴格實作 `ui_audio.h` 所有介面，不可依賴外部 `.wav` / `.mp3` / `.ttf` 檔案。
- 執行 `build.bat` 必須零錯誤、零警告編譯通過。
```

---

## 5. `test/qa-playtest`（測試與整合驗收分支）

```text
你現在正在負責《赤霞關・破城之戰》的 `test/qa-playtest` 測試分支，請先閱讀 `AGENTS.md`、`tests/QA_CHECKLIST.md` 與 `tests/smoke_test.c`。

【負責範圍（僅限修改以下檔案）】
- `tests/smoke_test.c`、`tests/run_playtest.bat`、`tests/QA_CHECKLIST.md`（若發現遊戲模組 Bug，請回報明確檔案與行號，不要直接越權改動功能分支程式）。

【測試任務】
1. 整合 `dev` 分支的最新程式碼後，執行 `tests\run_playtest.bat`，驗證 `build\ChixiaPass.exe` 與 `build\ChixiaPass_smoke_test.exe` 皆可零警告編譯通過。
2. 擴充 `tests/smoke_test.c` 的自動化驗證項目：
   - 檢查 100～200 敵兵生成與 `MAX_ENEMIES` 物件池不越界。
   - 模擬手動與 `GAME_MODE_AUTO_DEMO` 連擊、震飛狀態轉換（`ALIVE` → `KNOCKBACK` → `TUMBLE` → `DOWN`）與炎爆施放後各項數值（座標、血量、`time_scale`）皆無 `NaN` 或異常溢出。
   - 實測並記錄幀時間與 60 FPS 效能表現、單一 `.exe` 獨立啟動結果，以及 1080P 展示影片輸出檔案是否可正常播放。
3. 逐項核對並更新 `tests/QA_CHECKLIST.md`，整理出待修正的 Bug 清單或發佈驗收報告。

【完成標準】
- 如實回報編譯、冒煙測試與實機遊玩結果（若受限於 Windows 執行原則或硬體環境限制，須明確標示未實測項目，不得偽造通過紀錄）。
```
