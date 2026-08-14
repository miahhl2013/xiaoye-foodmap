/**
 * NFC 碰一碰收款设备 - ESP32 固件
 *
 * 硬件：
 *   ESP32-WROOM-32D + SSD1306 OLED + 4x4矩阵键盘 + WS2812 LED + 蜂鸣器
 *
 * 工作流程：
 *   1. 收银员在键盘上输入金额，按 # 确认
 *   2. 设备通过 WiFi POST 金额到后端，创建订单
 *   3. OLED 显示"等待支付 ¥XX.XX"，LED 蓝色呼吸
 *   4. 客户手机碰 NFC 标签 → 打开 H5 → 看到金额 → 确认支付
 *   5. 后端通过 WebSocket 推送支付结果给设备
 *   6. OLED 显示成功/失败，LED 绿/红，蜂鸣器提示
 *   7. 按 * 清除，回到待机
 */

#include <WiFi.h>
#include <HTTPClient.h>
#include <WebSocketsClient.h>
#include <ArduinoJson.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <Keypad.h>
#include <Adafruit_NeoPixel.h>

// ==================== 配置 ====================

// WiFi
const char* WIFI_SSID     = "YOUR_WIFI_SSID";
const char* WIFI_PASSWORD = "YOUR_WIFI_PASSWORD";

// 后端
const char* SERVER_HOST = "pay.yourbank.com";
const int   SERVER_PORT = 443;
const char* SERVER_URL  = "https://pay.yourbank.com";

// 设备
const char* DEVICE_ID   = "DEVICE_001";
const char* DEVICE_TOKEN = "YOUR_DEVICE_TOKEN"; // 设备认证令牌

// ==================== 引脚定义 ====================

#define OLED_SDA     21
#define OLED_SCL     22
#define LED_PIN      4
#define BUZZER_PIN   15
#define LED_COUNT    12

// 4x4 矩阵键盘
const byte ROWS = 4;
const byte COLS = 4;
char keys[ROWS][COLS] = {
  {'1','2','3','A'},
  {'4','5','6','B'},
  {'7','8','9','C'},
  {'*','0','#','D'}
};
byte rowPins[ROWS] = {13, 12, 14, 27};
byte colPins[COLS] = {26, 25, 33, 32};

// ==================== 全局对象 ====================

Adafruit_SSD1306 display(128, 64, &Wire, -1);
Keypad keypad = Keypad(makeKeymap(keys), rowPins, colPins, ROWS, COLS);
Adafruit_NeoPixel strip(LED_COUNT, LED_PIN, NEO_GRB + NEO_KHZ800);
WebSocketsClient webSocket;
HTTPClient http;

// ==================== 状态机 ====================

enum DeviceState {
  STATE_IDLE,           // 待机：显示"请输入金额"
  STATE_INPUTTING,      // 输入中：正在键入金额
  STATE_WAITING_PAY,    // 等待支付：已创建订单，等客户碰一碰支付
  STATE_PAY_SUCCESS,    // 支付成功
  STATE_PAY_FAILED,     // 支付失败
  STATE_OFFLINE         // 离线：WiFi断开
};

DeviceState state = STATE_IDLE;
String currentOrderId = "";
String inputBuffer = "";       // 金额输入缓冲（分为单位，如 "1550" = ¥15.50）
unsigned long stateTime = 0;   // 状态进入时间
int ledBreathVal = 0;
int ledBreathDir = 1;

// ==================== 工具函数 ====================

// 分转元显示字符串  "1550" -> "15.50"
String fenToYuan(const String& fen) {
  if (fen.length() == 0) return "0.00";
  if (fen.length() <= 2) {
    String prefix = "0.";
    if (fen.length() == 1) return prefix + "0" + fen;
    return prefix + fen;
  }
  String intPart = fen.substring(0, fen.length() - 2);
  String decPart = fen.substring(fen.length() - 2);
  return intPart + "." + decPart;
}

// 蜂鸣器
void beep(int durationMs = 50) {
  digitalWrite(BUZZER_PIN, HIGH);
  delay(durationMs);
  digitalWrite(BUZZER_PIN, LOW);
}

void beepSuccess() {
  beep(100); delay(80); beep(100); delay(80); beep(200);
}

void beepError() {
  beep(200); delay(100); beep(300);
}

// LED
void setLEDColor(uint8_t r, uint8_t g, uint8_t b) {
  for (int i = 0; i < LED_COUNT; i++) {
    strip.setPixelColor(i, strip.Color(r, g, b));
  }
  strip.show();
}

void ledOff() {
  strip.clear();
  strip.show();
}

// LED 呼吸效果
void ledBreath(uint8_t r, uint8_t g, uint8_t b) {
  ledBreathVal += ledBreathDir * 5;
  if (ledBreathVal >= 255) { ledBreathVal = 255; ledBreathDir = -1; }
  if (ledBreathVal <= 0)   { ledBreathVal = 0;   ledBreathDir = 1; }
  float ratio = ledBreathVal / 255.0;
  setLEDColor((uint8_t)(r * ratio), (uint8_t)(g * ratio), (uint8_t)(b * ratio));
}

// ==================== OLED 显示 ====================

void displayIdle() {
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 0);
  display.println("NFC Payment Terminal");
  display.drawLine(0, 12, 128, 12, SSD1306_WHITE);
  display.setTextSize(2);
  display.setCursor(10, 22);
  display.println("Ready");
  display.setTextSize(1);
  display.setCursor(0, 45);
  display.println("Enter amount:");
  display.setCursor(0, 55);
  display.println("Press # to confirm");
  display.display();
}

void displayInputting() {
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 0);
  display.println("Amount:");
  display.drawLine(0, 12, 128, 12, SSD1306_WHITE);
  display.setTextSize(2);
  display.setCursor(10, 25);
  String yuan = fenToYuan(inputBuffer);
  display.print("¥");
  display.println(yuan);
  display.setTextSize(1);
  display.setCursor(0, 55);
  display.println("# confirm  * clear");
  display.display();
}

void displayWaitingPay() {
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 0);
  display.println("Waiting for payment");
  display.drawLine(0, 12, 128, 12, SSD1306_WHITE);
  display.setTextSize(2);
  display.setCursor(10, 22);
  display.print("¥");
  display.println(fenToYuan(inputBuffer));
  display.setTextSize(1);
  display.setCursor(0, 48);
  display.println("Order: " + currentOrderId.substring(0, 16));
  display.setCursor(0, 57);
  display.println("Customer: tap NFC");
  display.display();
}

void displaySuccess() {
  display.clearDisplay();
  display.setTextSize(2);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(15, 5);
  display.println("SUCCESS");
  display.setTextSize(1);
  display.setCursor(0, 25);
  display.println("Amount: ¥" + fenToYuan(inputBuffer));
  display.setCursor(0, 38);
  display.println("Order: " + currentOrderId.substring(0, 18));
  display.setCursor(0, 52);
  display.println("Press * to reset");
  display.display();
}

void displayFailed(const String& reason) {
  display.clearDisplay();
  display.setTextSize(2);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(20, 5);
  display.println("FAILED");
  display.setTextSize(1);
  display.setCursor(0, 25);
  display.println("Reason: " + reason);
  display.setCursor(0, 52);
  display.println("Press * to retry");
  display.display();
}

void displayOffline() {
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 0);
  display.println("OFFLINE");
  display.setCursor(0, 16);
  display.println("WiFi disconnected");
  display.setCursor(0, 30);
  display.println("Reconnecting...");
  display.display();
}

// ==================== 后端通信 ====================

// 创建订单
bool createOrder(const String& amountFen, String& outOrderId) {
  http.begin(String(SERVER_URL) + "/api/order/create");
  http.addHeader("Content-Type", "application/json");
  http.addHeader("X-Device-Id", DEVICE_ID);
  http.addHeader("X-Device-Token", DEVICE_TOKEN);

  String body = "{\"amount_fen\":" + amountFen + ",\"device_id\":\"" + DEVICE_ID + "\"}";

  int code = http.POST(body);

  if (code == 200) {
    String resp = http.getString();
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, resp);
    if (!err && doc["code"] == 0) {
      outOrderId = doc["data"]["order_id"].as<String>();
      http.end();
      return true;
    }
  }

  http.end();
  return false;
}

// WebSocket 事件处理
void onWebSocketEvent(WStype_t type, uint8_t* payload, size_t length) {
  switch (type) {
    case WStype_DISCONNECTED:
      Serial.println("[WS] Disconnected");
      break;

    case WStype_CONNECTED:
      Serial.println("[WS] Connected");
      // 发送设备注册
      {
        String msg = "{\"type\":\"register\",\"device_id\":\"" + String(DEVICE_ID) + "\"}";
        webSocket.sendTXT(msg);
      }
      break;

    case WStype_TEXT: {
      Serial.printf("[WS] Received: %s\n", payload);

      JsonDocument doc;
      DeserializationError err = deserializeJson(doc, payload);
      if (err) break;

      String msgType = doc["type"].as<String>();

      if (msgType == "pay_result") {
        String orderId = doc["order_id"].as<String>();
        String result  = doc["result"].as<String>();  // "success" or "failed"
        String reason  = doc["reason"] | "";

        // 只处理当前订单
        if (orderId == currentOrderId) {
          if (result == "success") {
            state = STATE_PAY_SUCCESS;
            stateTime = millis();
            beepSuccess();
            setLEDColor(0, 255, 0);  // 绿色
          } else {
            state = STATE_PAY_FAILED;
            stateTime = millis();
            beepError();
            setLEDColor(255, 0, 0);  // 红色
            displayFailed(reason);
          }
        }
      }
      break;
    }

    default:
      break;
  }
}

// ==================== WiFi ====================

void connectWiFi() {
  Serial.println("Connecting WiFi...");
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < 20) {
    delay(500);
    Serial.print(".");
    attempts++;
  }

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println();
    Serial.print("WiFi connected! IP: ");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println("\nWiFi connect failed");
  }
}

// ==================== 状态机处理 ====================

void handleKeypadInput() {
  char key = keypad.getKey();
  if (!key) return;

  beep(30);  // 按键反馈

  switch (key) {
    case '#':  // 确认
      if (state == STATE_INPUTTING && inputBuffer.length() > 0) {
        // 创建订单
        String orderId;
        if (createOrder(inputBuffer, orderId)) {
          currentOrderId = orderId;
          state = STATE_WAITING_PAY;
          stateTime = millis();
          displayWaitingPay();
          setLEDColor(0, 0, 255);  // 蓝色
        } else {
          // 创建失败
          state = STATE_PAY_FAILED;
          stateTime = millis();
          beepError();
          setLEDColor(255, 0, 0);
          displayFailed("Order create failed");
        }
      }
      break;

    case '*':  // 清除/重置
      inputBuffer = "";
      currentOrderId = "";
      state = STATE_IDLE;
      stateTime = millis();
      displayIdle();
      ledOff();
      break;

    case 'A':  // 退格
      if (state == STATE_INPUTTING && inputBuffer.length() > 0) {
        inputBuffer.remove(inputBuffer.length() - 1);
        displayInputting();
      }
      break;

    case '0': case '1': case '2': case '3':
    case '4': case '5': case '6': case '7':
    case '8': case '9':
      if (state == STATE_IDLE) {
        state = STATE_INPUTTING;
        inputBuffer = "";
      }
      if (state == STATE_INPUTTING) {
        // 限制最大金额 999999 分 = ¥9999.99
        if (inputBuffer.length() < 6) {
          inputBuffer += key;
          displayInputting();
        }
      }
      break;

    default:
      break;
  }
}

void handleState() {
  switch (state) {
    case STATE_IDLE:
      // LED 关闭
      break;

    case STATE_INPUTTING:
      // LED 微弱白光
      setLEDColor(20, 20, 20);
      break;

    case STATE_WAITING_PAY:
      // 蓝色呼吸灯
      ledBreath(0, 0, 255);

      // 超时检查（5分钟）
      if (millis() - stateTime > 5 * 60 * 1000) {
        state = STATE_PAY_FAILED;
        stateTime = millis();
        beepError();
        setLEDColor(255, 0, 0);
        displayFailed("Timeout");
      }
      break;

    case STATE_PAY_SUCCESS:
      // 绿色常亮，30秒后自动回到待机
      if (millis() - stateTime > 30 * 1000) {
        inputBuffer = "";
        currentOrderId = "";
        state = STATE_IDLE;
        stateTime = millis();
        displayIdle();
        ledOff();
      }
      break;

    case STATE_PAY_FAILED:
      // 红色常亮，按 * 重置
      break;

    case STATE_OFFLINE:
      displayOffline();
      if (WiFi.status() == WL_CONNECTED) {
        state = STATE_IDLE;
        displayIdle();
      }
      break;
  }
}

// ==================== Setup & Loop ====================

void setup() {
  Serial.begin(115200);
  Serial.println("\n=== NFC Payment Device Boot ===");

  // OLED
  Wire.begin(OLED_SDA, OLED_SCL);
  if (!display.begin(SSD1306_SWITCHCAPVCC, 0x3C)) {
    Serial.println("OLED init failed!");
  }

  // LED
  strip.begin();
  strip.show();
  strip.setBrightness(80);

  // 蜂鸣器
  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, LOW);

  // 开机动画
  setLEDColor(0, 255, 0);
  beep(200);

  // 显示启动信息
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 0);
  display.println("Booting...");
  display.println("Device: " + String(DEVICE_ID));
  display.display();

  // WiFi
  connectWiFi();

  // WebSocket
  if (WiFi.status() == WL_CONNECTED) {
    webSocket.beginSSL(SERVER_HOST, SERVER_PORT, "/ws/device/" + String(DEVICE_ID));
    webSocket.onEvent(onWebSocketEvent);
    webSocket.setReconnectInterval(5000);
  }

  // 进入待机
  state = STATE_IDLE;
  displayIdle();
  setLEDColor(0, 0, 50);

  Serial.println("=== Ready ===");
}

void loop() {
  // WiFi 断线检测
  if (WiFi.status() != WL_CONNECTED) {
    if (state != STATE_OFFLINE) {
      state = STATE_OFFLINE;
      ledOff();
    }
    connectWiFi();
    if (WiFi.status() == WL_CONNECTED) {
      webSocket.beginSSL(SERVER_HOST, SERVER_PORT, "/ws/device/" + String(DEVICE_ID));
    }
    return;
  }

  // WebSocket 循环
  webSocket.loop();

  // 键盘输入
  handleKeypadInput();

  // 状态机
  handleState();

  delay(10);
}