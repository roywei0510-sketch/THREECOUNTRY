# 遊玩與整合測試清單（`test/qa-playtest`）

> 測試基準分支：`dev`（已完成 5 項整合 Bug 修正）  
> 驗證方式：`tests\run_playtest.bat`

## 1. 編譯與基礎檢查
- [x] `build.bat` 以 GCC `-std=c11 -Wall -Wextra -O2` **零錯誤、零警告**編譯出單一 `build\ChixiaPass.exe`
- [x] `build\ChixiaPass_smoke_test.exe` **零錯誤、零警告**編譯成功
- [ ] **未實測（受環境限制）**：`build\ChixiaPass_smoke_test.exe` 與 `build\ChixiaPass.exe` 在本測試機執行時被組織 **Windows Device Guard / Application Control 原則**阻擋啟動，尚未取得實機執行日誌（需於未受原則限制的個人電腦執行 `tests\run_playtest.bat` 與雙擊開啟驗證）

## 2. 畫面與效能驗收（待實機開窗環境執行）
- [ ] 視窗解析度為 `1920×1080`
- [ ] 場上同時出現 `100～200` 名敵兵時幀率穩定接近 `60 FPS`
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

## 5. 整合 Bug 修正紀錄（已於 `dev` 全數修正）

1. **[FIXED / CRITICAL] `combat_render_enemies_and_vfx` 在 Shader 綁定狀態下以固定管線繪圖**
   - **修正**：於 `src/engine.c` 移除 Pass 1 對固定管線的呼叫，並在 Pass 2 全程保持 `engine_render_sync_fixed_pipeline()` 渲染場景、呂布與敵兵／VFX；同時對齊 `render_player.yaw` 與自動攝影機朝向（`+ ENGINE_PI`）。

2. **[FIXED / HIGH] 炎爆慢動作 `combat.time_scale` 被雙重乘算（實際變 `0.04x`）**
   - **修正**：於 `src/engine.c` 傳入未縮放 `fixed_dt` 給 `combat_update()`，避免與 `src/combat_vfx.c` 內部 `sim_dt` 重複相乘。

3. **[FIXED / HIGH] 手動移動重複疊加 & `player.action_timer` 計時方向相反**
   - **修正**：於 `src/engine.c` 移除重複的 `handle_baseline_manual_motion()` 改由 `combat_vfx.c` 統一控制位移與 Hitstop；並於 `src/combat_vfx.c` 新增 `g_ctx.action_elapsed` 將攻擊／大絕 `player.action_timer` 改為與 `character_lubu.c` 一致的正向計時。

4. **[FIXED / MEDIUM] 炎爆鏡頭 `zoom_offset` 正負號定義相反（拉近變拉遠）且震動衰減重複計算**
   - **修正**：將 `src/combat_vfx.c` 炎爆 Phase 1 的 `zoom_offset` 目標值修正為 `+3.8f`（真正拉近），並於 `src/engine.c` 移除重複的 `shake_intensity` / `zoom_offset` 衰減。

5. **[FIXED / MEDIUM] 敵兵渲染前未重新開啟 `GL_LIGHTING`**
   - **修正**：於 `src/combat_vfx.c` 繪製敵兵主體批次前補上 `glEnable(GL_LIGHTING);`。
