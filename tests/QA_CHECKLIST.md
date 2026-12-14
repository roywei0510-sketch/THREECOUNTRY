# 遊玩與整合測試清單（`test/qa-playtest`）

> 測試基準分支：`test/qa-playtest`（已整合 `dev` 最新進度 `e1ef8d2`）  
> 驗證方式：`tests\run_playtest.bat`

## 1. 編譯與基礎檢查
- [x] `build.bat` 以 GCC `-std=c11 -Wall -Wextra -O2` **零錯誤、零警告**編譯出單一 `build\ChixiaPass.exe`
- [x] `build\ChixiaPass_smoke_test.exe` **零錯誤、零警告**編譯成功
- [ ] **未實測（受環境限制）**：`build\ChixiaPass_smoke_test.exe` 與 `build\ChixiaPass.exe` 在本測試機執行時被組織 **Windows Device Guard / Application Control 原則**阻擋啟動，尚未取得實機執行日誌（需於未受原則限制的個人電腦執行 `tests\run_playtest.bat` 與雙擊開啟驗證）

## 2. 畫面與效能驗收（待實機開窗環境執行）
- [ ] 視窗解析度為 `1920×1080`
- [ ] 場上同時出現 `100～200` 名敵兵時幀率穩定接近 `60 FPS`（`smoke_test.c` 已內建 600 幀模擬與 `QueryPerformanceCounter` 幀耗時量測）
- [ ] 赤霞關場景完整顯示：夕陽天空、紅色城門、城牆、軍旗、秋季楓樹、石板地面、陰影、落葉與煙霧

## 3. 角色與操作驗收（待實機開窗環境執行）
- [ ] 呂布造型正確：黑金重甲、紅披風、雙長雉雞翎、方天畫戟
- [ ] `WASD` 移動與背部追蹤攝影機順暢不卡牆
- [ ] `左鍵` 普通攻擊與連擊可大範圍擊飛、翻滾、倒地敵兵，有 Hitstop 與鏡頭震動
- [ ] `右鍵` 「炎爆」大絕招：鏡頭拉近、短暫慢動作、巨大火焰衝擊波、周圍敵兵震飛
- [ ] 支援**手動遊玩模式**與**自動戰鬥展示模式**切換

## 4. 介面、音效與影片輸出驗收（待實機開窗環境執行）
- [ ] 左上角顯示《赤霞關・破城之戰》，右側顯示大型金色連擊數字（繁體中文、黑紅金風格）
- [ ] 戰鼓、揮舞、命中、爆炸、敵人落地音效正常播放不破音
- [ ] 成功輸出 `1080P` 遊戲戰鬥展示影片且畫面／音訊無異常

---

## 5. 整合程式碼審查發現之待修正 Bug 清單（嚴禁於測試分支越權修改）

1. **[CRITICAL] `combat_render_enemies_and_vfx` 在 Shader 綁定狀態下以固定管線繪圖，導致敵兵與特效可能完全不顯示**
   - **檔案與行號**：`src/engine.c` L221–L222、L229–L230；`src/combat_vfx.c` L1518–L1544、L1594–L1727
   - **說明**：`combat_vfx.c` 使用固定管線 `glVertexPointer` / `glNormalPointer` / `glColorPointer` + `glDrawArrays` 繪製士兵與特效，但 `src/engine.c` L221 先綁定 `shadow_prog` 呼叫它（Shadow Map 會抓不到正確位置），L229 又先呼叫 `engine_render_bind_lit_program()` 綁定 Instanced Shader 再呼叫它（該 Shader 期待 `aInstModel` 實例屬性而非固定管線指標）。
   - **建議修法**：在 `src/engine.c` 移除 Pass 1 對固定管線 `combat_render_enemies_and_vfx` 的呼叫，並在 Pass 2 呼叫 `combat_render_enemies_and_vfx` 前維持 `engine_render_sync_fixed_pipeline()`（不要切換到 `lit_prog`）。

2. **[HIGH] 炎爆慢動作 `combat.time_scale` 被雙重乘算，導致時間流速降為 `0.04x`（幾乎凍結）**
   - **檔案與行號**：`src/engine.c` L201–L208；`src/combat_vfx.c` L1129、L1801
   - **說明**：`src/engine.c` L202 已計算 `sim_dt = fixed_dt * scale` 並傳給 `combat_update(state, sim_dt)`，而 `src/combat_vfx.c` L1801 又再做一次 `float sim_dt = raw_dt * state->combat.time_scale;`。炎爆期間 `time_scale = 0.20f` 時，敵兵實際只剩 `0.04x` 速度，連帶 `combat_vfx.c` L1129 的大絕招演出計時器也被放慢 5 倍。
   - **建議修法**：統一由 `engine.c` 傳入未縮放的 `fixed_dt` 給 `combat_update`，或由 `combat_vfx.c` 直接信任傳入的 `dt` 不再二次乘以 `time_scale`。

3. **[HIGH] 手動模式 `WASD` 重複移動與 `player.action_timer` 遞增／遞減方向衝突**
   - **檔案與行號**：`src/engine.c` L99–L118、L205–L208；`src/combat_vfx.c` L1036–L1055、L1129、L1176、L1230–L1245；`src/character_lubu.c` L51–L67、L264
   - **說明**：
     1. `engine.c` L205 的 `handle_baseline_manual_motion` 與 `combat_vfx.c` L1036–L1055 同時讀取鍵盤並移動 `player.position` 與覆寫 `player.yaw`，造成移動速度疊加且 Hitstop 期間仍能移動。
     2. `character_lubu.c` L264 將 `action_timer += dt`（從 0 正向計時查表 L51–L67），但 `combat_vfx.c` L1129、L1176 卻將 `action_timer -= sim_dt`（倒數至 0），兩者方向相反會造成攻擊／大絕動畫倒放或動作異常。
   - **建議修法**：移除 `src/engine.c` 的 `handle_baseline_manual_motion` 改由 `combat_vfx.c` 統一處理移動，並統一 `action_timer` 的計時方向（例如改為正向累加並由 `combat_vfx.c` 判斷總時長結束）。

4. **[MEDIUM] 炎爆鏡頭 `zoom_offset` 正負號定義相反（拉近變拉遠）且震動衰減重複計算**
   - **檔案與行號**：`src/engine.c` L61、L88–L94；`src/combat_vfx.c` L1135、L1784–L1789
   - **說明**：`src/engine.c` L61 計算 `base_dist = 7.5f - cam->zoom_offset`（正值為拉近），但 `src/combat_vfx.c` L1135 將 `zoom_offset` 設為 `-3.8f`，導致施放炎爆時攝影機距離反而被拉遠至 `11.3` 公尺；另兩處皆對 `shake_intensity` 做指數／線性衰減。
   - **建議修法**：將 `combat_vfx.c` L1135 的目標值改為正值（例如 `+3.8f`），並統一由 `engine.c` 衰減 `shake_intensity` 與 `zoom_offset`。

5. **[MEDIUM] 敵兵渲染前未重新開啟 `GL_LIGHTING`**
   - **檔案與行號**：`src/combat_vfx.c` L1513、L1529–L1540
   - **說明**：L1513 繪製地面陰影前呼叫了 `glDisable(GL_LIGHTING)`，但 L1530 繪製敵兵主體時僅呼叫 `glEnable(GL_COLOR_MATERIAL)` 而未呼叫 `glEnable(GL_LIGHTING)`，導致敵兵可能以無光照純色顯示。
   - **建議修法**：在 `src/combat_vfx.c` L1530 前補上 `glEnable(GL_LIGHTING);`。
