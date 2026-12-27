# NodeMCU (ESP8266) BPC 68.5kHz 电波钟解码器（CMAX952 + 0.96" I2C OLED）

基于 **NodeMCU (ESP8266)**、中国国家授时中心 BPC 低频电波钟接收模块 **CMAX952**（68.5 kHz）与 **0.96 寸 I2C OLED（SSD1306 128×64）**，使用 **PlatformIO + Arduino 框架** 编写的电波钟解码固件。

程序解码 BPC 四进制脉宽时间码，在 **OLED 屏幕** 与 **串口（115200 波特率，纯输出、无交互命令）** 上同步显示公历时间、星期、**8421 BCD** 编码时间值与接收状态。

> **备注**：工程内 [platformio.ini](./platformio.ini) 仍保留了原 `esp01_1m` 环境配置（含扩展板原理图 [Schematic_esp01clock_2022-10-17.pdf](./Schematic_esp01clock_2022-10-17.pdf) 与 3D 图 [esp01-ext-3d.png](./esp01-ext-3d.png)），当前默认编译环境为 **`nodemcuv2`**。

---

## 功能特性

- **完整 BPC 68.5 kHz 协议解码**：支持 20 秒帧同步（P0 缺脉冲检测）、P1 帧索引（00/20/40s）、P3 偶校验与 AM/PM 复用、P4 偶校验与年份高位（+64）复用、闰年与合法日期校验。
- **0.96" I2C OLED 显示**：自动探测 `0x3C` / `0x3D` 地址，使用 100 kHz 标准 I2C 且仅在状态变化 / 秒级走时时刷新（降低对 68.5 kHz 天线的干扰）。
- **TCON 极性自适应**：默认启用 `AUTO` 模式，同时监听高电平有效和低电平有效脉冲，兼容不同批次 CMAX952 / CME6005 模块的倒相差异。
- **中断 + 环形缓冲区采集**：使用 `IRAM_ATTR` 外部中断仅记录边沿时间戳，主循环异步解码，避免 ESP8266 看门狗复位。
- **降低射频干扰**：启动后自动关闭 ESP8266 Wi-Fi（`WIFI_OFF` + `forceSleepBegin()`），减少 3.3V 电源纹波和电磁干扰。
- **纯输出串口日志**：已取消所有串口交互命令，串口仅输出启动信息、调试脉冲（可在 `config.h` 关闭）、解码帧与每秒时间/BCD。
- **便携式纯 C++ 解码库**：核心协议位于 [lib/BpcDecoder/](./lib/BpcDecoder/)，不依赖 Arduino API，附带主机单元测试。

---

## 硬件清单

| 器件 | 说明 |
| :--- | :--- |
| NodeMCU (ESP8266) | 主控，默认环境 `nodemcuv2`（USB 自动下载） |
| CMAX952 电波钟接收模块 | 中国 BPC 68.5 kHz 低频授时接收模块（配磁棒天线） |
| 0.96" I2C OLED（SSD1306） | 128×64 分辨率，I2C 地址 `0x3C`（兼容 `0x3D`） |
| 杜邦线若干 | 连接 NodeMCU、CMAX952 与 OLED |

---

## 接线说明（NodeMCU）

| NodeMCU 引脚 | ESP8266 GPIO | 连接外设引脚 | 说明 |
| :---: | :---: | :---: | :--- |
| **`D5`** | **GPIO14** | CMAX952 **`TCON`** | 解调时码输出 |
| **`D6`** | **GPIO12** | CMAX952 **`PCON (PON)`** | 电源使能控制，低电平有效（启动先 `HIGH` 500 ms 复位，再拉 `LOW` 开机） |
| **`D1`** | **GPIO5** | OLED **`SCL`** | I2C 时钟线（100 kHz） |
| **`D2`** | **GPIO4** | OLED **`SDA`** | I2C 数据线（100 kHz） |
| **`3V3`** | `3.3V` | CMAX952 **`VCC`** & OLED **`VCC`** | 3.3V 供电（切勿接 `VIN` / 5V） |
| **`GND`** | `GND` | CMAX952 **`GND`** & OLED **`GND`** | 共地 |

> **重要警告**：**切勿将 OLED 接到 NodeMCU 上的 `CLK`（GPIO6）或 `SDO`（GPIO7）引脚**！这两个引脚与内部 SPI Flash 总线直连，外部接设备或操作会导致 ESP8266 上电死机或无限重启。请使用标准 I2C 引脚 **`D1`（SCL）/ `D2`（SDA）**。

---

## OLED 界面说明

- **等待同步界面（`WAIT` / `RX xx/19`）**：
  - 顶部状态栏：`BPC 68.5kHz` + `WAIT`（或正在接收帧 `RX 05/19`）
  - 中部大字：`--:--:--`
  - 下部诊断：`Waiting BPC...` / `Receiving: XX/19`、`TCON:HIGH/LOW E:<边沿数>`、`L:H/L <脉宽>ms ERR:<错帧数>`
- **已同步界面（`SYNC`）**：
  - 顶部状态栏：`BPC 68.5kHz` + `SYNC`
  - 中部大字：`HH:MM:SS`（每秒本地走时刷新）
  - 下部信息：公历日期与星期/上下午（`YYYY-MM-DD Sun PM`）、8421 BCD 编码（`BCD YYMMDD HHMMSS`）、成功帧数与授时距今秒数/极性（`OK:1 A:12s HIGH`）

---

## 中国 BPC（68.5 kHz）协议说明

BPC 信号每秒发送 1 个脉冲，每 **20 秒** 为一帧（每分钟连续重复 3 帧：00-19s、20-39s、40-59s）。

### 脉宽与四进制符号对应关系

| 脉冲宽度（理想值） | 代码判定阈值（[include/config.h](./include/config.h)） | 四进制符号值 |
| :---: | :---: | :---: |
| 无脉冲（相邻脉冲起点间隔 ≈ 2000 ms） | 1750 ~ 2250 ms | **P0 帧起始标志** |
| 100 ms | 50 ~ 149 ms | `0` |
| 200 ms | 150 ~ 249 ms | `1` |
| 300 ms | 250 ~ 349 ms | `2` |
| 400 ms | 350 ~ 460 ms | `3` |

### 20 秒帧结构（索引 0 ~ 19）

| 秒索引 | 字段 | 位宽（四进制位） | 说明 |
| :---: | :---: | :---: | :--- |
| `0` | `P0` | - | 缺脉冲同步标志（间隔 2s 后出现的第一个脉冲即索引 `1`） |
| `1` | `P1` | 1 位 | 帧索引：`0`（00-19s）、`1`（20-39s）、`2`（40-59s） |
| `2` | `P2` | 1 位 | 预留位（通常为 `0`） |
| `3..4` | 时（Hour） | 2 位 | 12 小时制数值，程序同时兼容 `0..11` 与 `1..12` 编码方式 |
| `5..7` | 分（Minute） | 3 位 | 分钟 `0..59` |
| `8..9` | 星期（Weekday） | 2 位 | 星期 `1..7`（`1`=周一 … `7`=周日） |
| `10` | `P3` | 1 位 | **复用位**：bit1 = AM/PM（`0`=上午，`1`=下午）；bit0 = `sym[1..9]` 二进制 `1` 个数的偶校验 |
| `11..13` | 日（Day） | 3 位 | 日期 `1..31`（按当月天数与闰年校验） |
| `14..15` | 月（Month） | 2 位 | 月份 `1..12` |
| `16..18` | 年低位（Year Low） | 3 位 | 年份偏移量低 6 位（基准 2000 年） |
| `19` | `P4` | 1 位 | **复用位**：bit1 = 年份最高位（`+64`）；bit0 = `sym[11..18]` 二进制 `1` 个数的偶校验 |

> **关于 BCD 输出**：BPC 帧本身是四进制脉宽编码，固件解码出 `year/month/day/hour/minute/second` 后，同时调用 `BpcDecoder::toBcd()` 计算并在 OLED 与串口上输出标准的 **8421 BCD** 十六进制表示（格式 `YYMMDD HHMMSS`）。

---

## 编译、烧录与运行（PlatformIO）

项目配置见 [platformio.ini](./platformio.ini)，默认环境为 **`nodemcuv2`**（会自动拉取 `Adafruit SSD1306` 与 `Adafruit GFX Library` 依赖）。

```bash
# 编译
pio run

# 烧录（多串口时加 --upload-port COMx）
pio run -t upload

# 打开串口监视器（纯输出，115200 波特率）
pio device monitor -b 115200

# 运行主机单元测试（可选）
pio test -e native
```

---

## 串口输出示例

```text
============================================================
ESP8266 BPC 68.5kHz Radio Clock Decoder (CMAX952)
Board   : NodeMCU (ESP8266)
Pins    : TCON -> D5 (GPIO14), PCON -> D6 (GPIO12)
OLED    : SSD1306 128x64 I2C (SCL=GPIO5/D1, SDA=GPIO4/D2)
Mode    : Polarity=AUTO | Pullup=OFF | Debug=ON | DoubleVerify=OFF
============================================================
[OLED] SSD1306 ready at 0x3C (SCL=GPIO5, SDA=GPIO4)
[INIT] Listening for BPC 68.5kHz signal on D5 (GPIO14) (level=LOW, pullup=OFF)...
[DIAG] TCON=LOW | Pullup=OFF | Edges=+0 (total=0) | LastRaw=LOW:0ms
...
============================================================
[BPC OK] Polarity=HIGH | Frame=P1:0 (00-19s) | PM
[RAW] P0=- 00 20 320 13 3 123 30 122 1
[DEC] 2026-12-27 20:56:19 周日 (Sun) | BCD: 26-12-27 20:56:19
============================================================
[TIME] 2026-12-27 20:56:20 周日 (Sun) | BCD: 26-12-27 20:56:20 | SyncAge: 1s
```

---

## 配置参数说明

所有常用参数集中在 [include/config.h](./include/config.h)（修改后重新编译烧录）：

- `BPC_TCON_PULLUP_DEFAULT`：默认 `false`（纯 `INPUT`，按 CME6005 手册建议）；若模块为开漏输出，改为 `true`。
- `BPC_DEFAULT_POLARITY_MODE`：默认 `BPC_POLARITY_AUTO`（自动兼容高/低有效）；可锁定为 `BPC_POLARITY_ACTIVE_HIGH` 或 `BPC_POLARITY_ACTIVE_LOW`。
- `BPC_DEBUG_PULSES_DEFAULT`：默认 `true`（未同步前打印脉冲宽度与 `[DIAG]` 心跳）。
- `BPC_REQUIRE_DOUBLE_VERIFY`：默认 `false`（首帧校验通过即同步）；改为 `true` 则要求连续两帧相差 `+20s` 才同步。

---

## 目录结构

```text
esp01_ext_bpc/
├── include/
│   └── config.h                          # 引脚（NodeMCU + OLED / ESP-01）、极性、脉宽阈值
├── lib/
│   └── BpcDecoder/
│       ├── BpcDecoder.h                  # BPC 68.5kHz 解码器头文件（纯 C++）
│       └── BpcDecoder.cpp                # BPC 协议编解码与状态机实现
├── src/
│   └── main.cpp                          # ESP8266 主程序（中断采集、OLED 显示、串口输出）
├── test/
│   └── test_bpc_decoder/
│       └── test_bpc_decoder.cpp          # BPC 解码器单元测试
├── platformio.ini                        # PlatformIO 工程配置（默认 nodemcuv2）
├── Schematic_esp01clock_2022-10-17.pdf   # 旧版 ESP-01 扩展板原理图（备查）
├── esp01-ext-3d.png                      # 旧版 ESP-01 扩展板 3D 图（备查）
├── .gitignore
└── README.md
```
