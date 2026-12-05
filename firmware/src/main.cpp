#include <Arduino.h>
#include <Arduino_RouterBridge.h>

// High level: HIGH = ติด, LOW = ดับ
// สายแดง = ไปหน้า, สายดำ = ถอย
// เลี้ยวซ้าย/ขวา = สปิน คนละทาง
// ห้ามเปิดแดงกับดำของมอเตอร์ตัวเดียวกันพร้อมกัน
int rightRed = 12;    // D12 IN1 มอเตอร์ขวา (เดินหน้า)
int rightBlack = 11;  // D11 IN2 มอเตอร์ขวา (ถอยหลัง)
int leftRed = 10;     // D10 IN3 มอเตอร์ซ้าย (เดินหน้า)
int leftBlack = 9;    // D9  IN4 มอเตอร์ซ้าย (ถอยหลัง)
int pumpPin = 8;      // D8 ปั๊มน้ำ เปิด/ปิด

// ============================================================================
// Ultrasonic 6 ตัว รอบลำเรือ (ทำงานเฉพาะโหมด AUTO เท่านั้น — โหมด MANUAL ไม่ใช้งาน)
// ฝั่งซ้าย: หน้าซ้าย (D2,D3), ข้างซ้าย (D4,D5), หลังซ้าย (A2/D16, A3/D17)
// ฝั่งขวา: หน้าขวา (D6,D7), ข้างขวา (A0/D14, A1/D15), หลังขวา (A4/D18, A5/D19)
// ============================================================================
enum UsIndex {
  US_FL = 0,  // หน้าซ้าย  (Front-Left)
  US_SL = 1,  // ข้างซ้าย  (Side-Left)
  US_FR = 2,  // หน้าขวา   (Front-Right)
  US_SR = 3,  // ข้างขวา   (Side-Right)
  US_RL = 4,  // หลังซ้าย  (Rear-Left)
  US_RR = 5,  // หลังขวา   (Rear-Right)
  US_COUNT = 6
};

const int US_TRIG_PIN[US_COUNT] = {
  2,   // US_FL: D2
  4,   // US_SL: D4
  6,   // US_FR: D6
  A0,  // US_SR: D14 (A0)
  A2,  // US_RL: D16 (A2)
  A4   // US_RR: D18 (A4)
};

const int US_ECHO_PIN[US_COUNT] = {
  3,   // US_FL: D3
  5,   // US_SL: D5
  7,   // US_FR: D7
  A1,  // US_SR: D15 (A1)
  A3,  // US_RL: D17 (A3)
  A5   // US_RR: D19 (A5)
};

// ยิงสลับไขว้ทแยงมุม (หน้าซ้าย -> หลังขวา -> ข้างซ้าย -> หน้าขวา -> หลังซ้าย -> ข้างขวา)
// เพื่อป้องกันคลื่นสะท้อนในสระ/ร่องน้ำกวนกันเอง 100%
const int US_PING_ORDER[US_COUNT] = {
  US_FL, US_RR, US_SL, US_FR, US_RL, US_SR
};

// ระยะควบคุมสำหรับงานภาคสนามจริง (คำนึงถึงใบพัดสีเหลืองด้านข้างและช่องเก็บขยะกลางลำ)
const float FRONT_LIMIT_CM = 18.0f;           // หน้า < 18 cm สั่งหลบ (ไม่กวนช่องเก็บขยะกลางลำ)
const float FRONT_CLEAR_CM = 24.0f;           // หน้าพ้นระยะปลอดภัย >= 24 cm
const float SIDE_LIMIT_CM = 22.0f;            // ข้าง < 22 cm สั่งหลบ (เผื่อระยะใบพัดกังหันสีเหลืองที่ยื่นออกนอกท่อ)
const float SIDE_CLEAR_CM = 27.0f;            // ข้างพ้นระยะปลอดภัย >= 27 cm
const float REAR_LIMIT_CM = 15.0f;            // หลัง < 15 cm สั่งหลบตามสเปก
const float REAR_CLEAR_CM = 19.0f;            // หลังพ้นระยะปลอดภัย >= 19 cm
const float STERN_SPIN_GUARD_CM = 13.0f;      // กันท้ายปัดชนขณะหมุนตัวหลบด้านหน้า
const float SIDE_GUARD_CM = 14.0f;            // กันเบียดตลิ่งอีกฝั่งขณะเลี้ยวโค้ง
const float MIN_VALID_DIST_CM = 2.0f;         // กรองสัญญาณรบกวนติดหน้าหัววัด (< 2.0 cm)
const float MAX_VALID_DIST_CM = 150.0f;       // ระยะใช้งานจริงสูงสุด 150 cm (ไกลกว่านี้ถือว่าโล่ง)

const unsigned long US_PING_INTERVAL_MS = 32; // ยิงทีละตัวทุก 32ms (ครบ 6 ตัวใน ~192ms)
const unsigned long US_REPORT_INTERVAL_MS = 150; // ส่งค่าระยะขึ้นเว็บทุก 150ms (~6.6 Hz)
const int US_CONFIRM_HITS = 2;                // ยืนยันเจอติดกัน 2 ครั้งกันน้ำกระเซ็นหลอก

// จังหวะเวลาควบคุมมอเตอร์และถนอมรีเลย์ 30A / เกียร์ JGY370
const unsigned long BRAKE_MOVING_MS = 200;    // หยุดพักรีเลย์ก่อนเปลี่ยนทิศทางขณะกำลังแล่น
const unsigned long BRAKE_IDLE_MS = 80;       // ตอบสนองไวเมื่อจอดนิ่งอยู่แล้ว
const unsigned long POST_BRAKE_MS = 160;      // พักรีเลย์ก่อนสลับจากถอยหลังเป็นหมุนตัว
const unsigned long MIN_CURVE_MS = 600;       // เลี้ยวโค้งเดินหน้าขั้นต่ำ
const unsigned long MAX_CURVE_MS = 1400;      // เลี้ยวโค้งเดินหน้าสูงสุด
const unsigned long MIN_STRAIGHT_MS = 650;    // เดินหน้าตรงถอนตัวขั้นต่ำ
const unsigned long MAX_STRAIGHT_MS = 1400;   // เดินหน้าตรงถอนตัวสูงสุด
const unsigned long MIN_SPIN_MS = 500;        // หมุนหลบด้านหน้าขั้นต่ำ
const unsigned long MAX_SPIN_MS = 1250;       // หมุนหลบด้านหน้าสูงสุด
const unsigned long BACK_ESCAPE_MS = 800;     // ถอยหลังออกจากกำแพง/ซอกอับด้านหน้า
const unsigned long POST_TURN_MS = 520;       // หมุนเบนหัวปกติหลังถอย
const unsigned long DEADEND_TURN_MS = 950;    // หมุนกลับลำกรณีเข้าซอกตัน 3 ด้าน (หน้า+ซ้าย+ขวา)
const unsigned long CLEAR_FORWARD_MS = 450;   // เดินหน้าตรงตั้งลำก่อนหยุดรอคำสั่ง
const unsigned long POST_AVOID_HOLD_MS = 450; // หยุดนิ่งพักรีเลย์/ทรงตัวบนน้ำหลังหลบเสร็จก่อนรับคำสั่งใหม่

enum MoveState {
  MOVE_STOP = 0,
  MOVE_FORWARD,
  MOVE_BACK,
  MOVE_SPIN_LEFT,
  MOVE_SPIN_RIGHT,
  MOVE_CURVE_LEFT,
  MOVE_CURVE_RIGHT
};

enum AvoidStage {
  AVOID_NONE = 0,
  AVOID_BRAKE,
  AVOID_PRIMARY,
  AVOID_POST_BRAKE,
  AVOID_POST_TURN,
  AVOID_CLEAR_FORWARD,
  AVOID_SETTLE_HOLD
};

enum AvoidTrigger {
  TRIG_NONE = 0,
  TRIG_REAR,
  TRIG_FRONT,
  TRIG_SIDE
};

enum EscapePlan {
  PLAN_FWD_CURVE_LEFT = 0,   // เดินหน้าเลี้ยวซ้าย (มอเตอร์ขวาเดินหน้า ซ้ายหยุด)
  PLAN_FWD_CURVE_RIGHT,      // เดินหน้าเลี้ยวขวา (มอเตอร์ซ้ายเดินหน้า ขวาหยุด)
  PLAN_FWD_STRAIGHT,         // เดินหน้าตรงถอนตัว
  PLAN_SPIN_LEFT,            // หมุนซ้ายหลบสิ่งกีดขวาง
  PLAN_SPIN_RIGHT,           // หมุนขวาหลบสิ่งกีดขวาง
  PLAN_BACK_THEN_TURN        // ถอยหลังตรงแล้วหมุนหลบ (กรณีหน้าตันหรือซอกอับ)
};

int estop = 0;
bool autoMode = false;
MoveState currentMove = MOVE_STOP;
AvoidStage avoidStage = AVOID_NONE;
AvoidTrigger pendingTrigger = TRIG_NONE;
EscapePlan escapePlan = PLAN_FWD_STRAIGHT;
int postTurnDir = 0;  // -1 = เลี้ยวซ้าย, +1 = เลี้ยวขวา, 0 = ไม่ต้องเลี้ยวเพิ่ม
bool postTurnIsSpin = false;
unsigned long postTurnDurationMs = POST_TURN_MS;

unsigned long stageStartMs = 0;
unsigned long stageDurationMs = 0;
unsigned long lastUsPingMs = 0;
unsigned long lastUsReportMs = 0;
int pingOrderIdx = 0;

float usDistCm[US_COUNT] = {-1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f};
float usHistCm[US_COUNT][3] = {
  {-1.0f, -1.0f, -1.0f},
  {-1.0f, -1.0f, -1.0f},
  {-1.0f, -1.0f, -1.0f},
  {-1.0f, -1.0f, -1.0f},
  {-1.0f, -1.0f, -1.0f},
  {-1.0f, -1.0f, -1.0f}
};
int usHistIdx[US_COUNT] = {0, 0, 0, 0, 0, 0};
int usNearHits[US_COUNT] = {0, 0, 0, 0, 0, 0};
int usMissStreak[US_COUNT] = {0, 0, 0, 0, 0, 0};
int usClearHits[US_COUNT] = {2, 2, 2, 2, 2, 2};

// GPS u-blox NEO-6M on D0 (RX) / D1 (TX) via Serial1 (9600 baud)
String nmeaLine = "";
String lastRawSentence = "";
unsigned long gpsByteCount = 0;
unsigned long gpsSentenceCount = 0;
double latestLat = 0.0;
double latestLon = 0.0;
int satelliteCount = 0;
bool hasGpsFix = false;
unsigned long lastGpsReportMs = 0;

double nmeaToDecimal(const String &coord, const String &hemi) {
  if (coord.length() < 4) return 0.0;
  double raw = coord.toDouble();
  int degrees = (int)(raw / 100.0);
  double minutes = raw - (degrees * 100.0);
  double dec = degrees + (minutes / 60.0);
  if (hemi == "S" || hemi == "W") {
    dec = -dec;
  }
  return dec;
}

void parseNmeaLine(const String &line) {
  if (!line.startsWith("$")) return;
  gpsSentenceCount++;
  lastRawSentence = line;

  bool isRmc = line.startsWith("$GPRMC,") || line.startsWith("$GNRMC,");
  bool isGga = line.startsWith("$GPGGA,") || line.startsWith("$GNGGA,");
  if (!isRmc && !isGga) return;

  String fields[14];
  int fieldIdx = 0;
  int start = 0;
  int len = line.length();
  for (int i = 0; i < len && fieldIdx < 14; i++) {
    char c = line.charAt(i);
    if (c == ',' || c == '*') {
      fields[fieldIdx++] = line.substring(start, i);
      start = i + 1;
      if (c == '*') break;
    }
  }
  if (start < len && fieldIdx < 14) {
    fields[fieldIdx++] = line.substring(start);
  }

  if (isRmc && fieldIdx >= 7) {
    if (fields[2] == "A" && fields[3].length() > 0 && fields[5].length() > 0) {
      double lat = nmeaToDecimal(fields[3], fields[4]);
      double lon = nmeaToDecimal(fields[5], fields[6]);
      if (lat != 0.0 && lon != 0.0) {
        latestLat = lat;
        latestLon = lon;
        hasGpsFix = true;
      }
    }
  } else if (isGga && fieldIdx >= 8) {
    int fixQuality = fields[6].toInt();
    satelliteCount = fields[7].toInt();
    if (fixQuality > 0 && fields[2].length() > 0 && fields[4].length() > 0) {
      double lat = nmeaToDecimal(fields[2], fields[3]);
      double lon = nmeaToDecimal(fields[4], fields[5]);
      if (lat != 0.0 && lon != 0.0) {
        latestLat = lat;
        latestLon = lon;
        hasGpsFix = true;
      }
    }
  }
}

void motorsOff() {
  digitalWrite(rightRed, LOW);
  digitalWrite(rightBlack, LOW);
  digitalWrite(leftRed, LOW);
  digitalWrite(leftBlack, LOW);
  currentMove = MOVE_STOP;
}

void pumpOff() {
  digitalWrite(pumpPin, LOW);
}

void goForward() {
  motorsOff();
  if (estop == 0) {
    digitalWrite(rightRed, HIGH);
    digitalWrite(leftRed, HIGH);
    currentMove = MOVE_FORWARD;
  }
}

void goBack() {
  motorsOff();
  if (estop == 0) {
    digitalWrite(rightBlack, HIGH);
    digitalWrite(leftBlack, HIGH);
    currentMove = MOVE_BACK;
  }
}

void spinLeft() {
  motorsOff();
  if (estop == 0) {
    digitalWrite(rightRed, HIGH);
    digitalWrite(leftBlack, HIGH);
    currentMove = MOVE_SPIN_LEFT;
  }
}

void spinRight() {
  motorsOff();
  if (estop == 0) {
    digitalWrite(rightBlack, HIGH);
    digitalWrite(leftRed, HIGH);
    currentMove = MOVE_SPIN_RIGHT;
  }
}

// เดินหน้าเลี้ยวซ้าย: ดันเฉพาะมอเตอร์ขวาไปข้างหน้า (ซ้ายหยุด)
void curveForwardLeft() {
  motorsOff();
  if (estop == 0) {
    digitalWrite(rightRed, HIGH);
    currentMove = MOVE_CURVE_LEFT;
  }
}

// เดินหน้าเลี้ยวขวา: ดันเฉพาะมอเตอร์ซ้ายไปข้างหน้า (ขวาหยุด)
void curveForwardRight() {
  motorsOff();
  if (estop == 0) {
    digitalWrite(leftRed, HIGH);
    currentMove = MOVE_CURVE_RIGHT;
  }
}

void pumpStart() {
  if (estop == 1) {
    pumpOff();
  } else {
    digitalWrite(pumpPin, HIGH);
  }
}

void resetUltrasonicState() {
  avoidStage = AVOID_NONE;
  pendingTrigger = TRIG_NONE;
  for (int i = 0; i < US_COUNT; i++) {
    usDistCm[i] = -1.0f;
    usHistCm[i][0] = -1.0f;
    usHistCm[i][1] = -1.0f;
    usHistCm[i][2] = -1.0f;
    usHistIdx[i] = 0;
    usNearHits[i] = 0;
    usMissStreak[i] = 0;
    usClearHits[i] = 2;
  }
}

void stopAll() {
  estop = 1;
  resetUltrasonicState();
  motorsOff();
  pumpOff();
}

void readyAgain() {
  estop = 0;
  resetUltrasonicState();
  motorsOff();
  pumpOff();
}

float limitForSensor(int idx) {
  if (idx == US_FL || idx == US_FR) return FRONT_LIMIT_CM;
  if (idx == US_SL || idx == US_SR) return SIDE_LIMIT_CM;
  return REAR_LIMIT_CM;
}

float clearForSensor(int idx) {
  if (idx == US_FL || idx == US_FR) return FRONT_CLEAR_CM;
  if (idx == US_SL || idx == US_SR) return SIDE_CLEAR_CM;
  return REAR_CLEAR_CM;
}

bool isNear(int idx) {
  float cm = usDistCm[idx];
  return (cm >= MIN_VALID_DIST_CM && cm < limitForSensor(idx));
}

bool isConfirmedNear(int idx) {
  return usNearHits[idx] >= US_CONFIRM_HITS;
}

// ยืนยันว่าพ้นระยะปลอดภัยจริง (กันกรณีตลิ่งเอียงสะท้อนหลุด -1 แค่ 1 ครั้งแล้วนึกว่าโล่ง)
bool isClear(int idx) {
  return usClearHits[idx] >= 2;
}

bool isCloserThan(int idx, float thresholdCm) {
  float cm = usDistCm[idx];
  return (cm >= MIN_VALID_DIST_CM && cm < thresholdCm);
}

float effectiveSpaceCm(int idx) {
  return (usDistCm[idx] < 0.0f) ? 999.0f : usDistCm[idx];
}

float readUltrasonicCm(int idx) {
  int trigPin = US_TRIG_PIN[idx];
  int echoPin = US_ECHO_PIN[idx];
  digitalWrite(trigPin, LOW);
  delayMicroseconds(2);
  digitalWrite(trigPin, HIGH);
  delayMicroseconds(10);
  digitalWrite(trigPin, LOW);

  unsigned long duration = pulseIn(echoPin, HIGH, 9500UL);
  if (duration == 0) {
    return -1.0f;
  }
  float cm = (duration * 0.0343f) / 2.0f;
  if (cm < MIN_VALID_DIST_CM || cm > MAX_VALID_DIST_CM) {
    return -1.0f;
  }
  return cm;
}

float filterMedian3(int idx, float rawCm) {
  usHistCm[idx][usHistIdx[idx]] = rawCm;
  usHistIdx[idx] = (usHistIdx[idx] + 1) % 3;

  float vals[3];
  int validCount = 0;
  for (int i = 0; i < 3; i++) {
    if (usHistCm[idx][i] >= MIN_VALID_DIST_CM) {
      vals[validCount++] = usHistCm[idx][i];
    }
  }
  if (validCount == 0) {
    return -1.0f;
  }
  if (validCount == 1) {
    return (rawCm >= MIN_VALID_DIST_CM) ? rawCm : -1.0f;
  }
  if (validCount == 2) {
    return (rawCm >= MIN_VALID_DIST_CM) ? ((vals[0] + vals[1]) * 0.5f) : vals[0];
  }
  float a = vals[0], b = vals[1], c = vals[2];
  float mn = (a < b) ? ((a < c) ? a : c) : ((b < c) ? b : c);
  float mx = (a > b) ? ((a > c) ? a : c) : ((b > c) ? b : c);
  return a + b + c - mn - mx;
}

void sampleNextUltrasonic(unsigned long now) {
  if (now - lastUsPingMs < US_PING_INTERVAL_MS) {
    return;
  }
  lastUsPingMs = now;

  int idx = US_PING_ORDER[pingOrderIdx];
  pingOrderIdx = (pingOrderIdx + 1) % US_COUNT;

  float rawCm = readUltrasonicCm(idx);
  float lim = limitForSensor(idx);
  float clr = clearForSensor(idx);

  if (rawCm >= MIN_VALID_DIST_CM) {
    float smoothCm = filterMedian3(idx, rawCm);
    usDistCm[idx] = (smoothCm >= MIN_VALID_DIST_CM) ? smoothCm : rawCm;
    usMissStreak[idx] = 0;
    if (usDistCm[idx] < lim) {
      if (usNearHits[idx] < 10) usNearHits[idx]++;
      usClearHits[idx] = 0;
    } else {
      usNearHits[idx] = 0;
      if (usDistCm[idx] >= clr) {
        if (usClearHits[idx] < 10) usClearHits[idx] += 2;
      } else {
        usClearHits[idx] = 0;
      }
    }
  } else {
    usMissStreak[idx]++;
    if (usNearHits[idx] > 0 && usMissStreak[idx] == 1) {
      // คงค่าเดิมไว้ 1 รอบกรณีตลิ่งเอียงสะท้อนแฉลบ
    } else {
      filterMedian3(idx, -1.0f);
      usDistCm[idx] = -1.0f;
      usNearHits[idx] = 0;
      if (usClearHits[idx] < 10) usClearHits[idx]++;
    }
  }
}

void printUltrasonicReadings() {
  Monitor.print(" FL=");
  Monitor.print(usDistCm[US_FL], 1);
  Monitor.print(" SL=");
  Monitor.print(usDistCm[US_SL], 1);
  Monitor.print(" FR=");
  Monitor.print(usDistCm[US_FR], 1);
  Monitor.print(" SR=");
  Monitor.print(usDistCm[US_SR], 1);
  Monitor.print(" RL=");
  Monitor.print(usDistCm[US_RL], 1);
  Monitor.print(" RR=");
  Monitor.println(usDistCm[US_RR], 1);
}

void enterPostAvoidHold(unsigned long now) {
  motorsOff();
  avoidStage = AVOID_SETTLE_HOLD;
  stageStartMs = now;
  pendingTrigger = TRIG_NONE;
  for (int i = 0; i < US_COUNT; i++) {
    usNearHits[i] = 0;
  }
  Monitor.print("US_AVOID_DONE");
  printUltrasonicReadings();
}

// เลือกฝั่งที่กว้างกว่าสำหรับหมุนหนี (-1 = หมุนซ้าย, +1 = หมุนขวา)
int chooseWiderTurnDir() {
  float sl = effectiveSpaceCm(US_SL);
  float fl = effectiveSpaceCm(US_FL);
  float sr = effectiveSpaceCm(US_SR);
  float fr = effectiveSpaceCm(US_FR);
  float leftRoom = (sl < fl) ? sl : fl;
  float rightRoom = (sr < fr) ? sr : fr;
  return (leftRoom >= rightRoom) ? -1 : 1;
}

void startEscapeFromTrigger(unsigned long now, AvoidTrigger trigger) {
  postTurnDir = 0;
  postTurnIsSpin = false;
  postTurnDurationMs = POST_TURN_MS;

  bool flNear = isNear(US_FL);
  bool frNear = isNear(US_FR);
  bool slNear = isNear(US_SL);
  bool srNear = isNear(US_SR);
  bool rlNear = isNear(US_RL);
  bool rrNear = isNear(US_RR);

  if (trigger == TRIG_REAR) {
    if (flNear && frNear) {
      int dir = chooseWiderTurnDir();
      if (dir < 0) {
        escapePlan = PLAN_SPIN_LEFT;
        spinLeft();
      } else {
        escapePlan = PLAN_SPIN_RIGHT;
        spinRight();
      }
    } else if (rrNear && !rlNear && !slNear && !flNear) {
      // หลังขวาใกล้ฝั่งเดียว + ซ้ายว่าง -> เดินหน้าเลี้ยวซ้ายให้หลังขวาพ้น < 15 cm
      escapePlan = PLAN_FWD_CURVE_LEFT;
      curveForwardLeft();
    } else if (rlNear && !rrNear && !srNear && !frNear) {
      // หลังซ้ายใกล้ฝั่งเดียว + ขวาว่าง -> เดินหน้าเลี้ยวขวาให้หลังซ้ายพ้น < 15 cm
      escapePlan = PLAN_FWD_CURVE_RIGHT;
      curveForwardRight();
    } else {
      // ใกล้หลังทั้งคู่ หรือด้านข้างติดตลิ่ง -> เดินหน้าตรงถอนท้ายออกจากกำแพงก่อน
      escapePlan = PLAN_FWD_STRAIGHT;
      if (rrNear && rlNear) {
        if (usDistCm[US_RR] + 2.5f < usDistCm[US_RL] && !slNear) {
          postTurnDir = -1;
        } else if (usDistCm[US_RL] + 2.5f < usDistCm[US_RR] && !srNear) {
          postTurnDir = 1;
        }
      }
      goForward();
    }
  } else if (trigger == TRIG_FRONT) {
    bool rearBlocked = rlNear || rrNear;
    bool culDeSac = flNear && frNear && slNear && srNear;

    if (flNear && frNear) {
      int turnDir = chooseWiderTurnDir();
      if (!rearBlocked) {
        // ด้านหน้าขวางทั้งคู่ (หรือเข้าซอกตัน 3 ด้าน) -> ถอยหลังตรงออกมาก่อนแล้วหมุนกลับ/เบนออก
        escapePlan = PLAN_BACK_THEN_TURN;
        postTurnDir = turnDir;
        postTurnIsSpin = true;
        postTurnDurationMs = culDeSac ? DEADEND_TURN_MS : POST_TURN_MS;
        goBack();
      } else {
        if (turnDir < 0) {
          escapePlan = PLAN_SPIN_LEFT;
          spinLeft();
        } else {
          escapePlan = PLAN_SPIN_RIGHT;
          spinRight();
        }
      }
    } else if (flNear && !frNear) {
      // หน้าซ้ายใกล้ -> หมุนขวาหลบ (แต่ถ้าขวาหรือท้ายติดสิ่งกีดขวาง ให้ถอยตั้งหลักก่อน)
      if (!srNear && !isCloserThan(US_RL, STERN_SPIN_GUARD_CM) && !isCloserThan(US_RR, STERN_SPIN_GUARD_CM)) {
        escapePlan = PLAN_SPIN_RIGHT;
        spinRight();
      } else if (!rearBlocked) {
        escapePlan = PLAN_BACK_THEN_TURN;
        postTurnDir = 1;
        postTurnIsSpin = true;
        goBack();
      } else {
        escapePlan = PLAN_SPIN_RIGHT;
        spinRight();
      }
    } else {
      // หน้าขวาใกล้ -> หมุนซ้ายหลบ (แต่ถ้าซ้ายหรือท้ายติดสิ่งกีดขวาง ให้ถอยตั้งหลักก่อน)
      if (!slNear && !isCloserThan(US_RL, STERN_SPIN_GUARD_CM) && !isCloserThan(US_RR, STERN_SPIN_GUARD_CM)) {
        escapePlan = PLAN_SPIN_LEFT;
        spinLeft();
      } else if (!rearBlocked) {
        escapePlan = PLAN_BACK_THEN_TURN;
        postTurnDir = -1;
        postTurnIsSpin = true;
        goBack();
      } else {
        escapePlan = PLAN_SPIN_LEFT;
        spinLeft();
      }
    }
  } else {
    // TRIG_SIDE: ข้างซ้ายหรือข้างขวาชิดตลิ่ง (< 22 cm ป้องกันใบพัดกังหันสีเหลืองชนตลิ่ง)
    bool frontBlocked = flNear && frNear;
    bool rearBlocked = rlNear || rrNear;

    if (srNear && !slNear) {
      if (!flNear && !frontBlocked) {
        escapePlan = PLAN_FWD_CURVE_LEFT;
        curveForwardLeft();
      } else if (!rearBlocked) {
        escapePlan = PLAN_BACK_THEN_TURN;
        postTurnDir = -1;
        postTurnIsSpin = true;
        goBack();
      } else {
        enterPostAvoidHold(now);
        return;
      }
    } else if (slNear && !srNear) {
      if (!frNear && !frontBlocked) {
        escapePlan = PLAN_FWD_CURVE_RIGHT;
        curveForwardRight();
      } else if (!rearBlocked) {
        escapePlan = PLAN_BACK_THEN_TURN;
        postTurnDir = 1;
        postTurnIsSpin = true;
        goBack();
      } else {
        enterPostAvoidHold(now);
        return;
      }
    } else {
      enterPostAvoidHold(now);
      return;
    }
  }

  avoidStage = AVOID_PRIMARY;
  stageStartMs = now;

  Monitor.print("US_AVOID trig=");
  Monitor.print((int)trigger);
  Monitor.print(" plan=");
  Monitor.print((int)escapePlan);
  printUltrasonicReadings();
}

void updateAllUltrasonics(unsigned long now) {
  // อ่านค่าระยะวนทีละตัวเสมอเพื่อส่งแสดงผลบนหน้าเว็บ (เฉพาะการสั่งมอเตอร์หลบจะทำงานในโหมด AUTO เท่านั้น)
  sampleNextUltrasonic(now);

  // โหมด MANUAL หรือ E-STOP ห้ามแทรกแซงมอเตอร์เด็ดขาด 100%
  if (!autoMode || estop == 1) {
    if (avoidStage != AVOID_NONE) {
      resetUltrasonicState();
    }
    return;
  }

  // ช่วงพักนิ่งหลังหลบเสร็จ เพื่อให้เรือทรงตัวและถนอมหน้ารีเลย์ก่อนรับคำสั่งรอบถัดไป
  if (avoidStage == AVOID_SETTLE_HOLD) {
    if (now - stageStartMs >= POST_AVOID_HOLD_MS) {
      avoidStage = AVOID_NONE;
    }
    return;
  }

  // 1. ขั้นตอนหลบสิ่งกีดขวางที่กำลังทำงานอยู่
  if (avoidStage == AVOID_BRAKE) {
    if (now - stageStartMs >= stageDurationMs) {
      startEscapeFromTrigger(now, pendingTrigger);
    }
    return;
  }

  if (avoidStage == AVOID_PRIMARY) {
    unsigned long elapsed = now - stageStartMs;

    if (escapePlan == PLAN_FWD_CURVE_LEFT) {
      if (isCloserThan(US_FL, 15.0f) || isCloserThan(US_FR, 15.0f)) {
        enterPostAvoidHold(now);
        return;
      }
      if (isCloserThan(US_RL, SIDE_GUARD_CM) || isCloserThan(US_SL, SIDE_GUARD_CM)) {
        escapePlan = PLAN_FWD_STRAIGHT;
        goForward();
        return;
      }
      bool cleared = (pendingTrigger == TRIG_SIDE) ? isClear(US_SR) : isClear(US_RR);
      if ((elapsed >= MIN_CURVE_MS && cleared) || elapsed >= MAX_CURVE_MS) {
        if (!isNear(US_FL) && !isNear(US_FR)) {
          goForward();
          avoidStage = AVOID_CLEAR_FORWARD;
          stageStartMs = now;
        } else {
          enterPostAvoidHold(now);
        }
      }
      return;
    }

    if (escapePlan == PLAN_FWD_CURVE_RIGHT) {
      if (isCloserThan(US_FL, 15.0f) || isCloserThan(US_FR, 15.0f)) {
        enterPostAvoidHold(now);
        return;
      }
      if (isCloserThan(US_RR, SIDE_GUARD_CM) || isCloserThan(US_SR, SIDE_GUARD_CM)) {
        escapePlan = PLAN_FWD_STRAIGHT;
        goForward();
        return;
      }
      bool cleared = (pendingTrigger == TRIG_SIDE) ? isClear(US_SL) : isClear(US_RL);
      if ((elapsed >= MIN_CURVE_MS && cleared) || elapsed >= MAX_CURVE_MS) {
        if (!isNear(US_FL) && !isNear(US_FR)) {
          goForward();
          avoidStage = AVOID_CLEAR_FORWARD;
          stageStartMs = now;
        } else {
          enterPostAvoidHold(now);
        }
      }
      return;
    }

    if (escapePlan == PLAN_FWD_STRAIGHT) {
      if (isCloserThan(US_FL, 15.0f) || isCloserThan(US_FR, 15.0f)) {
        enterPostAvoidHold(now);
        return;
      }
      bool bothRearClear = isClear(US_RL) && isClear(US_RR);
      if ((elapsed >= MIN_STRAIGHT_MS && bothRearClear) || elapsed >= MAX_STRAIGHT_MS) {
        if (postTurnDir < 0 && !isNear(US_SL)) {
          curveForwardLeft();
          avoidStage = AVOID_POST_TURN;
          stageStartMs = now;
        } else if (postTurnDir > 0 && !isNear(US_SR)) {
          curveForwardRight();
          avoidStage = AVOID_POST_TURN;
          stageStartMs = now;
        } else {
          enterPostAvoidHold(now);
        }
      }
      return;
    }

    if (escapePlan == PLAN_SPIN_LEFT) {
      // กันท้ายเรือหรือใบพัดซ้ายปัดไปชนสิ่งกีดขวางระหว่างหมุนตัว
      if (isCloserThan(US_RL, STERN_SPIN_GUARD_CM) || isCloserThan(US_RR, STERN_SPIN_GUARD_CM)) {
        enterPostAvoidHold(now);
        return;
      }
      if ((elapsed >= MIN_SPIN_MS && isClear(US_FR)) || elapsed >= MAX_SPIN_MS) {
        enterPostAvoidHold(now);
      }
      return;
    }

    if (escapePlan == PLAN_SPIN_RIGHT) {
      // กันท้ายเรือหรือใบพัดขวาปัดไปชนสิ่งกีดขวางระหว่างหมุนตัว
      if (isCloserThan(US_RL, STERN_SPIN_GUARD_CM) || isCloserThan(US_RR, STERN_SPIN_GUARD_CM)) {
        enterPostAvoidHold(now);
        return;
      }
      if ((elapsed >= MIN_SPIN_MS && isClear(US_FL)) || elapsed >= MAX_SPIN_MS) {
        enterPostAvoidHold(now);
      }
      return;
    }

    if (escapePlan == PLAN_BACK_THEN_TURN) {
      // ขณะถอยหลังต้องคอยเช็กเซนเซอร์หลัง 2 ตัวตลอด! ถ้าหลัง < 15 cm หยุดถอยแล้วพักรีเลย์ก่อนหมุนทันที
      bool rearDanger = isCloserThan(US_RL, REAR_LIMIT_CM) || isCloserThan(US_RR, REAR_LIMIT_CM);
      if (rearDanger || elapsed >= BACK_ESCAPE_MS) {
        motorsOff();
        avoidStage = AVOID_POST_BRAKE;
        stageStartMs = now;
      }
      return;
    }
    return;
  }

  if (avoidStage == AVOID_POST_BRAKE) {
    if (now - stageStartMs >= POST_BRAKE_MS) {
      if (postTurnDir < 0) {
        spinLeft();
      } else {
        spinRight();
      }
      avoidStage = AVOID_POST_TURN;
      stageStartMs = now;
    }
    return;
  }

  if (avoidStage == AVOID_POST_TURN) {
    // กันท้ายปัดชนขณะหมุนหลังถอย
    if (postTurnIsSpin &&
        (isCloserThan(US_RL, STERN_SPIN_GUARD_CM) || isCloserThan(US_RR, STERN_SPIN_GUARD_CM))) {
      enterPostAvoidHold(now);
      return;
    }
    if (now - stageStartMs >= postTurnDurationMs) {
      if (!postTurnIsSpin && !isNear(US_FL) && !isNear(US_FR)) {
        goForward();
        avoidStage = AVOID_CLEAR_FORWARD;
        stageStartMs = now;
      } else {
        enterPostAvoidHold(now);
      }
    }
    return;
  }

  if (avoidStage == AVOID_CLEAR_FORWARD) {
    if (isCloserThan(US_FL, 15.0f) || isCloserThan(US_FR, 15.0f) ||
        (now - stageStartMs >= CLEAR_FORWARD_MS)) {
      enterPostAvoidHold(now);
    }
    return;
  }

  // 2. โหมดเฝ้าระวังอิสระอัตโนมัติ (AVOID_NONE) — เซนเซอร์ทุกตัวทำงานได้เองทันทีโดยไม่ต้องรอเงื่อนไขอื่น
  bool rearHit = isConfirmedNear(US_RL) || isConfirmedNear(US_RR);
  bool frontHit = isConfirmedNear(US_FL) || isConfirmedNear(US_FR);
  bool sideLeftHit = isConfirmedNear(US_SL);
  bool sideRightHit = isConfirmedNear(US_SR);
  // ตรวจเฉพาะกรณีชิดตลิ่งฝั่งเดียวจริง ๆ (ถ้าอีกฝั่งก็แคบ < 22 cm ด้วย แปลว่าเป็นร่องน้ำแคบ ให้แล่นตรงผ่านได้ไม่หักชนอีกฝั่ง)
  bool sideOneHit = (sideLeftHit && !isNear(US_SR)) || (sideRightHit && !isNear(US_SL));

  // 2.1 กำลังถอยหลัง: เช็กหลัง (< 15 cm) และข้าง (< 22 cm) ทันที
  if (currentMove == MOVE_BACK) {
    if (rearHit) {
      motorsOff();
      pendingTrigger = TRIG_REAR;
      avoidStage = AVOID_BRAKE;
      stageStartMs = now;
      stageDurationMs = BRAKE_MOVING_MS;
      return;
    }
    if (sideOneHit) {
      motorsOff();
      pendingTrigger = TRIG_SIDE;
      avoidStage = AVOID_BRAKE;
      stageStartMs = now;
      stageDurationMs = BRAKE_MOVING_MS;
      return;
    }
    return;
  }

  // 2.2 กำลังเดินหน้า: เช็กหน้า (< 18 cm) -> ข้าง (< 22 cm) -> หลังเฉี่ยวข้างเดียว (< 15 cm)
  if (currentMove == MOVE_FORWARD) {
    if (frontHit) {
      motorsOff();
      pendingTrigger = TRIG_FRONT;
      avoidStage = AVOID_BRAKE;
      stageStartMs = now;
      stageDurationMs = BRAKE_MOVING_MS;
      return;
    }
    if (sideOneHit) {
      pendingTrigger = TRIG_SIDE;
      startEscapeFromTrigger(now, TRIG_SIDE);
      return;
    }
    if (rearHit && (isNear(US_RL) != isNear(US_RR))) {
      pendingTrigger = TRIG_REAR;
      startEscapeFromTrigger(now, TRIG_REAR);
      return;
    }
    return;
  }

  // 2.3 กำลังหมุนซ้าย/ขวา: เช็กครบทั้งหลัง หน้า และข้าง
  if (currentMove == MOVE_SPIN_LEFT || currentMove == MOVE_SPIN_RIGHT) {
    if (rearHit) {
      motorsOff();
      pendingTrigger = TRIG_REAR;
      avoidStage = AVOID_BRAKE;
      stageStartMs = now;
      stageDurationMs = BRAKE_MOVING_MS;
      return;
    }
    if (frontHit) {
      motorsOff();
      pendingTrigger = TRIG_FRONT;
      avoidStage = AVOID_BRAKE;
      stageStartMs = now;
      stageDurationMs = BRAKE_MOVING_MS;
      return;
    }
    if (sideOneHit) {
      motorsOff();
      pendingTrigger = TRIG_SIDE;
      avoidStage = AVOID_BRAKE;
      stageStartMs = now;
      stageDurationMs = BRAKE_MOVING_MS;
      return;
    }
    return;
  }

  // 2.4 จอดนิ่งอยู่ (MOVE_STOP): ทุกเซนเซอร์ทำงานอิสระด้วยตัวเองทันทีทุกครั้ง ไม่ต้องรอคำสั่งเคลื่อนที่ก่อน
  if (rearHit) {
    pendingTrigger = TRIG_REAR;
    avoidStage = AVOID_BRAKE;
    stageStartMs = now;
    stageDurationMs = BRAKE_IDLE_MS;
    return;
  }
  if (frontHit) {
    pendingTrigger = TRIG_FRONT;
    avoidStage = AVOID_BRAKE;
    stageStartMs = now;
    stageDurationMs = BRAKE_IDLE_MS;
    return;
  }
  if (sideOneHit) {
    pendingTrigger = TRIG_SIDE;
    avoidStage = AVOID_BRAKE;
    stageStartMs = now;
    stageDurationMs = BRAKE_IDLE_MS;
    return;
  }
}

void sendUltrasonicReport() {
  Monitor.print("US_DIST fl=");
  Monitor.print(usDistCm[US_FL], 1);
  Monitor.print(" sl=");
  Monitor.print(usDistCm[US_SL], 1);
  Monitor.print(" fr=");
  Monitor.print(usDistCm[US_FR], 1);
  Monitor.print(" sr=");
  Monitor.print(usDistCm[US_SR], 1);
  Monitor.print(" rl=");
  Monitor.print(usDistCm[US_RL], 1);
  Monitor.print(" rr=");
  Monitor.print(usDistCm[US_RR], 1);
  Monitor.print(" auto=");
  Monitor.print(autoMode ? "1" : "0");
  Monitor.print(" avoid=");
  Monitor.print((autoMode && avoidStage != AVOID_NONE) ? "1" : "0");
  Monitor.print(" plan=");
  Monitor.print((int)escapePlan);
  Monitor.print(" dir=");
  Monitor.println(postTurnDir);
}

void sendGpsDiagnostic() {
  Monitor.print("GPS_DIAG bytes=");
  Monitor.print(gpsByteCount);
  Monitor.print(" lines=");
  Monitor.print(gpsSentenceCount);
  Monitor.print(" fix=");
  Monitor.print(hasGpsFix ? "1" : "0");
  Monitor.print(" sats=");
  Monitor.print(satelliteCount);
  Monitor.print(" fl=");
  Monitor.print(usDistCm[US_FL], 1);
  Monitor.print(" sl=");
  Monitor.print(usDistCm[US_SL], 1);
  Monitor.print(" fr=");
  Monitor.print(usDistCm[US_FR], 1);
  Monitor.print(" sr=");
  Monitor.print(usDistCm[US_SR], 1);
  Monitor.print(" rl=");
  Monitor.print(usDistCm[US_RL], 1);
  Monitor.print(" rr=");
  Monitor.print(usDistCm[US_RR], 1);
  Monitor.print(" raw=");
  Monitor.println(lastRawSentence);
}

void runCommand(String command) {
  // คำสั่งฉุกเฉินและสลับโหมดทำงานทันทีเสมอ
  if (command == "CMD:ESTOP:ACTIVE") {
    stopAll();
    Monitor.print("ACK ");
    Monitor.println(command);
    return;
  }
  if (command == "CMD:ESTOP:RESET") {
    readyAgain();
    Monitor.print("ACK ");
    Monitor.println(command);
    return;
  }
  if (command == "CMD:INIT") {
    readyAgain();
    Monitor.print("ACK ");
    Monitor.println(command);
    return;
  }
  if (command == "CMD:DISCONNECT") {
    autoMode = false;
    resetUltrasonicState();
    motorsOff();
    pumpOff();
    Monitor.print("ACK ");
    Monitor.println(command);
    return;
  }
  if (command == "CMD:MODE:AUTO") {
    autoMode = true;
    resetUltrasonicState();
    Monitor.print("ACK ");
    Monitor.println(command);
    return;
  }
  if (command == "CMD:MODE:MANUAL") {
    // สลับกลับบังคับมือ: ปิด ultrasonic ทันที 100% ไม่ยุ่งกับการบังคับมือ
    autoMode = false;
    resetUltrasonicState();
    motorsOff();
    Monitor.print("ACK ");
    Monitor.println(command);
    return;
  }

  // คำสั่งปั๊มและเช็กสถานะทำงานได้อิสระ
  if (command == "CMD:OIL:START" || command == "CMD:PUMP:ON") {
    pumpStart();
  }
  if (command == "CMD:OIL:STOP" || command == "CMD:PUMP:OFF") {
    pumpOff();
  }
  if (command == "CMD:GPS:CHECK") {
    sendGpsDiagnostic();
  }

  // หากอยู่ในโหมด AUTO และกำลังหลบสิ่งกีดขวาง หรืออยู่ในช่วงพักทรงตัวหลังหลบเสร็จ (AVOID_SETTLE_HOLD)
  // ให้ตอบ ACK ปกติแต่ยังไม่เปลี่ยนมอเตอร์จนกว่าจะจบจังหวะพัก
  if (autoMode && avoidStage != AVOID_NONE) {
    Monitor.print("ACK ");
    Monitor.println(command);
    return;
  }

  if (command == "CMD:MOVE:FORWARD") {
    if (autoMode && (isConfirmedNear(US_FL) || isConfirmedNear(US_FR))) {
      motorsOff();
      pendingTrigger = TRIG_FRONT;
      avoidStage = AVOID_BRAKE;
      stageStartMs = millis();
      stageDurationMs = BRAKE_IDLE_MS;
    } else {
      goForward();
    }
  }
  if (command == "CMD:MOVE:BACK") {
    if (autoMode && (isConfirmedNear(US_RL) || isConfirmedNear(US_RR))) {
      motorsOff();
      pendingTrigger = TRIG_REAR;
      avoidStage = AVOID_BRAKE;
      stageStartMs = millis();
      stageDurationMs = BRAKE_IDLE_MS;
    } else {
      goBack();
    }
  }
  bool sideSingleBlocked =
      (isConfirmedNear(US_SL) && !isNear(US_SR)) ||
      (isConfirmedNear(US_SR) && !isNear(US_SL));
  if (command == "CMD:MOVE:LEFT") {
    if (autoMode && (isConfirmedNear(US_RL) || isConfirmedNear(US_RR))) {
      motorsOff();
      pendingTrigger = TRIG_REAR;
      avoidStage = AVOID_BRAKE;
      stageStartMs = millis();
      stageDurationMs = BRAKE_IDLE_MS;
    } else if (autoMode && sideSingleBlocked) {
      motorsOff();
      pendingTrigger = TRIG_SIDE;
      avoidStage = AVOID_BRAKE;
      stageStartMs = millis();
      stageDurationMs = BRAKE_IDLE_MS;
    } else {
      spinLeft();
    }
  }
  if (command == "CMD:MOVE:RIGHT") {
    if (autoMode && (isConfirmedNear(US_RL) || isConfirmedNear(US_RR))) {
      motorsOff();
      pendingTrigger = TRIG_REAR;
      avoidStage = AVOID_BRAKE;
      stageStartMs = millis();
      stageDurationMs = BRAKE_IDLE_MS;
    } else if (autoMode && sideSingleBlocked) {
      motorsOff();
      pendingTrigger = TRIG_SIDE;
      avoidStage = AVOID_BRAKE;
      stageStartMs = millis();
      stageDurationMs = BRAKE_IDLE_MS;
    } else {
      spinRight();
    }
  }
  if (command == "CMD:MOVE:STOP") {
    motorsOff();
  }

  Monitor.print("ACK ");
  Monitor.println(command);
}

void setup() {
  pinMode(rightRed, OUTPUT);
  pinMode(rightBlack, OUTPUT);
  pinMode(leftRed, OUTPUT);
  pinMode(leftBlack, OUTPUT);
  pinMode(pumpPin, OUTPUT);

  for (int i = 0; i < US_COUNT; i++) {
    pinMode(US_TRIG_PIN[i], OUTPUT);
#ifdef INPUT_PULLDOWN
    pinMode(US_ECHO_PIN[i], INPUT_PULLDOWN);
#else
    pinMode(US_ECHO_PIN[i], INPUT);
#endif
    digitalWrite(US_TRIG_PIN[i], LOW);
  }

  motorsOff();
  pumpOff();
  Serial1.begin(9600);
  Bridge.begin();
}

void loop() {
  while (Serial1.available() > 0) {
    char c = (char)Serial1.read();
    gpsByteCount++;
    if (c == '\n') {
      nmeaLine.trim();
      if (nmeaLine.length() > 0) {
        parseNmeaLine(nmeaLine);
      }
      nmeaLine = "";
    } else if (c != '\r' && nmeaLine.length() < 120) {
      nmeaLine += c;
    }
  }

  if (Monitor.begin() == false) {
    delay(20);
  } else {
    if (Monitor.available() > 0) {
      String command = Monitor.readStringUntil('\n');
      command.trim();
      if (command.length() > 0) {
        runCommand(command);
      }
    }
    unsigned long now = millis();
    updateAllUltrasonics(now);
    if (now - lastUsReportMs >= US_REPORT_INTERVAL_MS) {
      lastUsReportMs = now;
      sendUltrasonicReport();
    }
    if (now - lastGpsReportMs >= 1000) {
      lastGpsReportMs = now;
      if (hasGpsFix) {
        Monitor.print("GPS ");
        Monitor.print(latestLat, 6);
        Monitor.print(",");
        Monitor.println(latestLon, 6);
      } else {
        // Output periodic diag so Linux backend knows module rx status
        sendGpsDiagnostic();
      }
    }
  }
}
