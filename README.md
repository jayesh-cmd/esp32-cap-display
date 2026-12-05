# ESP32 Card Display

Scrolling bold banner display for an ESP32 + 1.8" ST7735 TFT screen, controllable from your phone over a built-in Wi-Fi hotspot (`ESP32-Card`).

## Components Needed
- **ESP32 Dev Board** (`esp32dev`)
- **1.8" ST7735 128×160 SPI TFT Display** (`ST7735_BLACKTAB`)
- **Jumper wires** and **USB data cable**

## Wiring
| ST7735 Pin | ESP32 Pin |
| --- | --- |
| `VCC` | `3.3V` |
| `GND` | `GND` |
| `SCK` / `SCLK` | `GPIO 18` |
| `SDA` / `MOSI` | `GPIO 23` |
| `CS` | `GPIO 5` |
| `DC` / `A0` | `GPIO 2` |
| `RST` | `GPIO 4` |
| `BL` / `LED` | `3.3V` |

## Software Dependencies
- Python tooling (see [requirements.txt](requirements.txt)): `platformio`, `pyserial`
- Firmware library (auto-installed via [platformio.ini](platformio.ini)): `bodmer/TFT_eSPI`

## How to Run
1. Install PlatformIO if needed:
   ```bash
   pip install -r requirements.txt
   ```
2. Connect the ESP32 to your computer and verify `upload_port` in [platformio.ini](platformio.ini) (currently `/dev/cu.usbserial-10`).
3. Build and flash:
   ```bash
   pio run -t upload
   ```
4. On your phone, connect to the **`ESP32-Card`** Wi-Fi network (no password) and open **`http://192.168.4.1`**.
5. Enter your message (`A–Z`, `0–9`, spaces, `!?.,-_:/+&'"`), adjust **Font Size**, **Scroll Speed**, and **Colors**, then tap **Update Screen** (settings are saved in flash).
