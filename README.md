# 🐠 CoreS3-Lite 霓虹分光稜鏡電子水族箱

專為 **M5Stack CoreS3-Lite** 設計的透明分光稜鏡（Pepper's Ghost）立體霓虹水族箱，搭配 **iPhone 藍牙傾斜飼料罐** 與 CoreS3-Lite 內建感測器互動！

## 📁 專案結構

```text
cores3-holo-aquarium/
├── firmware/                  # CoreS3-Lite PlatformIO 韌體專案（在 VS Code 開啟此資料夾）
│   ├── platformio.ini         # 自動安裝 M5Unified、M5GFX、NimBLE-Arduino
│   └── src/
│       ├── main.cpp           # BLE Server、BMI270 敲缸偵測、LTR-553ALS 距離感測、音效、渲染迴圈
│       ├── aquarium.h         # 霓虹熱帶魚 AI、水草、氣泡、飼料物理與波紋引擎
│       ├── ltr553.h           # CoreS3-Lite 內建 LTR-553ALS 距離感測器驅動
│       └── protocol.h         # 統一 BLE UUID 與控制指令協定（未來實體飼料罐可直接共用）
├── web/
│   ├── simulator.html         # 電腦即時模擬器（3D 稜鏡立體預覽＋原始螢幕＋感測器模擬）
│   └── feeder.html            # iPhone (Bluefy) / Android (Chrome) 藍牙傾斜飼料罐網頁
└── README.md
```

---

## 🎮 一、M5Stack 還沒到貨前：現在就能先玩！

1. 在電腦直接用 Chrome / Edge 雙擊打開 **`web/simulator.html`**。
2. 你可以直接：
   * 點擊透明稜鏡裡的水面，或按 **空白鍵（Space）** 投餵飼料，看霓虹魚轉身搶食、冒愛心光環與音效。
   * 切換上方的 **「🧊 3D 分光稜鏡立體預覽」** 與 **「📱 CoreS3 螢幕原始輸出」**，對照分光稜鏡需要的上下鏡像畫面。
   * 測試右側的 **「✊ 輕敲魚缸 (BMI270 IMU)」** 與 **「🖐️ 手掌距離感測 (LTR-553ALS)」** 滑桿。
3. **彩蛋連動**：同時用另一個瀏覽器分頁打開 **`web/feeder.html`**，在 `feeder.html` 裡點飼料罐、拖動角度滑桿或切換稜鏡模式，`simulator.html` 會即時同步反應！

---

## 🔧 二、CoreS3-Lite 到貨後：VS Code 燒錄步驟

### 1. 安裝 PlatformIO 擴充套件（只需做一次）
1. 打開 **VS Code** → 點左側擴充套件圖示（Extensions，`Ctrl+Shift+X`）。
2. 搜尋 **`PlatformIO IDE`** 並點擊安裝（安裝完成後依提示重啟 VS Code）。

### 2. 開啟並上傳韌體
1. 在 VS Code 選擇 **檔案 → 開啟資料夾**，選取本專案內的 **`firmware`** 資料夾。
2. 等待右下角 PlatformIO 自動下載 ESP32-S3 工具鏈與 `M5Unified`、`NimBLE-Arduino` 函式庫（第一次約需 2～5 分鐘）。
3. 用 USB-C 傳輸線（確認是可傳輸資料的線）連接 **CoreS3-Lite** 到電腦。
   * *若燒錄時抓不到 COM Port*：按住 CoreS3-Lite 側面 **Reset 鍵約 2 秒**直到內部綠燈亮起，放開即進入下載模式。
4. 點擊 VS Code 最下方藍色狀態列的 **`→`（PlatformIO: Upload）** 即可自動編譯並燒錄完成！

### 3. CoreS3-Lite 本機互動功能
| 感測器 / 介面 | 操作方式 | 水族箱反應 |
| :--- | :--- | :--- |
| **電容觸控螢幕** | 點擊魚缸任意處 | 直接在點擊位置掉落飼料 |
| **電容觸控螢幕** | 點擊**左上角** | 循環切換顯示模式（一般直看 / 30mm 稜鏡 / 25mm 稜鏡 / 左右鏡像） |
| **BMI270 6軸 IMU** | 輕敲桌子或魚缸外殼 | 魚群受驚嚇四散逃開＋水面波紋＋水聲 |
| **LTR-553ALS 距離感測** | 手掌緩慢靠近正面 | 魚群會好奇聚集到中央看你 |
| **LTR-553ALS 距離感測** | 手掌突然貼非常近 | 嚇到魚群四散 |
| **AW88298 1W 喇叭** | 互動觸發 | 播放入水噗通、吃飼料啵啵、受驚音效 |

---

## 📱 三、iPhone 藍牙傾斜飼料罐使用方式

因為 iPhone 的 Safari 不支援網頁藍牙（Web Bluetooth），請照以下步驟就能順暢連線：

1. 在 iPhone App Store 下載免費瀏覽器 **[Bluefy – Web BLE Browser](https://apps.apple.com/app/bluefy-web-ble-browser/id1492822055)**。
2. 將 `web/feeder.html` 放到任何支援 **HTTPS** 的免費靜態空間（例如建立一個 GitHub Repo，打開 **GitHub Pages**，即可得到 `https://你的帳號.github.io/xxx/feeder.html`）。
3. 用 **Bluefy** 打開該網址：
   * 點擊 **「📶 連線魚缸 BLE」** → 選擇 **`HoloAquarium-S3`**。
   * 點擊 **「🧭 啟用傾斜感應」** 允許動態與方向存取權限。
   * 像拿真的魚飼料罐一樣，把 iPhone 傾斜超過 45° 輕搖一下，魚缸就會同步掉下金黃飼料！
   * *(若 iOS 版本限制了 Bluefy 的陀螺儀權限，頁面上依然可以直接點擊飼料罐或拖動角度滑桿餵食，並可遠端切換稜鏡模式！)*

---

## 🧊 四、分光稜鏡（Beam Splitter Cube）採購與對位

* **推薦規格**：**50:50（1:1）半透半反膠合分光稜鏡立方體**（切勿買成 RGB 彩色合光稜鏡 / X-Cube）。
* **尺寸對應**：
  * **30 × 30 × 30 mm** → 切換至 **MODE 1（30mm 稜鏡，240×240 上下鏡像）**。
  * **25.4 × 25.4 × 25.4 mm（HoloCubic 同款）** → 切換至 **MODE 2（25mm 稜鏡，200×200 上下鏡像）**。
  * 若擺放角度造成左右顛倒，切換至 **MODE 3（左右鏡像）**，或直接透過手機網頁的「分光稜鏡顯示模式」遠端切換。
