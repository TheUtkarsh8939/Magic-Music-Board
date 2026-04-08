#include <Arduino.h>
#include <Wire.h>
#include <math.h>

// Raw speaker/coil diaphragm output on GPIO19
#define SPEAKER_PIN 19
#define SPEAKER_CHANNEL 0
#define SPEAKER_RESOLUTION_BITS 8
#define SDA_PIN 22
#define SCL_PIN 21
#define IMU_ADDR 0x68
#define TOUCH_PIN 4
#define TOUCH_THRESHOLD 30

// Registers shared by MPU6050/6500 family parts
#define REG_WHO_AM_I 0x75
#define REG_PWR_MGMT_1 0x6B
#define REG_GYRO_CONFIG 0x1B
#define REG_ACCEL_CONFIG 0x1C
#define REG_ACCEL_XOUT_H 0x3B

#define GRAVITY_MPS2 9.80665f
#define CALIBRATION_SAMPLES 300
#define ACCEL_DEADBAND_MPS2 0.12f
#define STILL_ACCEL_MPS2 0.16f
#define STILL_GYRO_DPS 2.0f
#define STILL_FRAMES_TO_ZERO 6
#define GRAVITY_ALPHA_STILL 0.08f
#define GRAVITY_ALPHA_MOVING 0.01f
#define VELOCITY_DAMPING 0.6f
#define CM_PER_SEMITONE 1.0f

static uint8_t whoAmI = 0;
static uint32_t lastUpdateUs = 0;

// Gravity estimate in sensor frame, updated continuously by low-pass filtering.
// This handles fixed 90-degree mounting and small tilt changes over time.
static float gravSx = 0.0f;
static float gravSy = 0.0f;
static float gravSz = 0.0f;

// Gyro bias at boot for stillness detection.
static float gyroBiasX = 0.0f;
static float gyroBiasY = 0.0f;
static float gyroBiasZ = 0.0f;

// Velocity and position in world frame (x horizontal, y height)
static float velX = 0.0f;
static float velY = 0.0f;
static float posX = 0.0f;
static float posY = 0.0f;
static uint8_t stillFrames = 0;
static bool wasTouched = false;
static float lastFrequencyHz = 0.0f;

bool i2cReadBytes(uint8_t reg, uint8_t *buffer, uint8_t len);
float vecNorm3(float x, float y, float z);
float frequencyFromYcm(float y_cm);
void zeroPositionReference();
void setupSpeakerPwm();
void driveSpeakerFrequency(float frequencyHz);

void mapMountedAxes(float sensorAx, float sensorAy, float sensorAz, float *worldX,
                    float *worldY) {
  // Sensor is mounted 90 degrees with pins facing downward.
  // Map to requested world frame: X = horizontal axis, Y = height axis.
  *worldX = sensorAx;
  *worldY = -sensorAz;
}

bool readIMUSample(float *ax_mps2, float *ay_mps2, float *az_mps2,
                   float *gx_dps, float *gy_dps, float *gz_dps,
                   float *tempC) {
  uint8_t raw[14];
  if (!i2cReadBytes(REG_ACCEL_XOUT_H, raw, 14)) {
    return false;
  }

  int16_t ax = (int16_t)((raw[0] << 8) | raw[1]);
  int16_t ay = (int16_t)((raw[2] << 8) | raw[3]);
  int16_t az = (int16_t)((raw[4] << 8) | raw[5]);
  int16_t tempRaw = (int16_t)((raw[6] << 8) | raw[7]);
  int16_t gx = (int16_t)((raw[8] << 8) | raw[9]);
  int16_t gy = (int16_t)((raw[10] << 8) | raw[11]);
  int16_t gz = (int16_t)((raw[12] << 8) | raw[13]);

  float sensorAx = (ax / 4096.0f) * GRAVITY_MPS2; // +/-8g in m/s^2
  float sensorAy = (ay / 4096.0f) * GRAVITY_MPS2;
  float sensorAz = (az / 4096.0f) * GRAVITY_MPS2;

  float gyroXdps = gx / 65.5f; // +/-500 dps
  float gyroYdps = gy / 65.5f;
  float gyroZdps = gz / 65.5f;

  *ax_mps2 = sensorAx;
  *ay_mps2 = sensorAy;
  *az_mps2 = sensorAz;
  *gx_dps = gyroXdps;
  *gy_dps = gyroYdps;
  *gz_dps = gyroZdps;
  *tempC = (tempRaw / 340.0f) + 36.53f;
  return true;
}

bool calibrateReference() {
  float sumAx = 0.0f;
  float sumAy = 0.0f;
  float sumAz = 0.0f;
  float sumGx = 0.0f;
  float sumGy = 0.0f;
  float sumGz = 0.0f;

  Serial.println("Keep IMU still: calibrating 0,0 reference...");
  for (int i = 0; i < CALIBRATION_SAMPLES; i++) {
    uint8_t raw[14];
    if (!i2cReadBytes(REG_ACCEL_XOUT_H, raw, 14)) {
      return false;
    }

    int16_t ax = (int16_t)((raw[0] << 8) | raw[1]);
    int16_t ay = (int16_t)((raw[2] << 8) | raw[3]);
    int16_t az = (int16_t)((raw[4] << 8) | raw[5]);
    int16_t gx = (int16_t)((raw[8] << 8) | raw[9]);
    int16_t gy = (int16_t)((raw[10] << 8) | raw[11]);
    int16_t gz = (int16_t)((raw[12] << 8) | raw[13]);

    sumAx += (ax / 4096.0f) * GRAVITY_MPS2;
    sumAy += (ay / 4096.0f) * GRAVITY_MPS2;
    sumAz += (az / 4096.0f) * GRAVITY_MPS2;
    sumGx += gx / 65.5f;
    sumGy += gy / 65.5f;
    sumGz += gz / 65.5f;

    delay(5);
  }

  gravSx = sumAx / CALIBRATION_SAMPLES;
  gravSy = sumAy / CALIBRATION_SAMPLES;
  gravSz = sumAz / CALIBRATION_SAMPLES;
  gyroBiasX = sumGx / CALIBRATION_SAMPLES;
  gyroBiasY = sumGy / CALIBRATION_SAMPLES;
  gyroBiasZ = sumGz / CALIBRATION_SAMPLES;

  return true;
}

float vecNorm3(float x, float y, float z) { return sqrtf(x * x + y * y + z * z); }

float frequencyFromYcm(float y_cm) {
  // 2.5 cm per semitone, centered at A4 = 440 Hz when y = 0 cm.
  int semitoneOffset = (int)lroundf(y_cm / CM_PER_SEMITONE);
  return 440.0f * powf(2.0f, semitoneOffset / 12.0f);
}

void zeroPositionReference() {
  posX = 0.0f;
  posY = 0.0f;
  velX = 0.0f;
  velY = 0.0f;
}

void setupSpeakerPwm() {
  ledcSetup(SPEAKER_CHANNEL, 440, SPEAKER_RESOLUTION_BITS);
  ledcAttachPin(SPEAKER_PIN, SPEAKER_CHANNEL);
  ledcWrite(SPEAKER_CHANNEL, 128);
}

void driveSpeakerFrequency(float frequencyHz) {
  if (frequencyHz < 20.0f) {
    ledcWrite(SPEAKER_CHANNEL, 0);
    return;
  }

  uint32_t frequency = (uint32_t)lroundf(frequencyHz);
  ledcWriteTone(SPEAKER_CHANNEL, frequency);
  ledcWrite(SPEAKER_CHANNEL, 128);
}

uint8_t i2cRead8(uint8_t reg) {
  Wire.beginTransmission(IMU_ADDR);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) {
    return 0xFF;
  }

  if (Wire.requestFrom((uint8_t)IMU_ADDR, (uint8_t)1) != 1) {
    return 0xFF;
  }

  return Wire.read();
}

bool i2cWrite8(uint8_t reg, uint8_t value) {
  Wire.beginTransmission(IMU_ADDR);
  Wire.write(reg);
  Wire.write(value);
  return Wire.endTransmission() == 0;
}

bool i2cReadBytes(uint8_t reg, uint8_t *buffer, uint8_t len) {
  Wire.beginTransmission(IMU_ADDR);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) {
    return false;
  }

  uint8_t received = Wire.requestFrom((uint8_t)IMU_ADDR, len);
  if (received != len) {
    return false;
  }

  for (uint8_t i = 0; i < len; i++) {
    buffer[i] = Wire.read();
  }
  return true;
}

void scanI2CBus() {
  Serial.println("Scanning I2C bus...");
  bool found = false;

  for (uint8_t address = 1; address < 127; address++) {
    Wire.beginTransmission(address);
    if (Wire.endTransmission() == 0) {
      Serial.printf("  Found device at 0x%02X\n", address);
      found = true;
    }
    delay(2);
  }

  if (!found) {
    Serial.println("  No I2C devices found.");
  }
  Serial.println();
}

bool initIMU() {
  whoAmI = i2cRead8(REG_WHO_AM_I);
  if (!(whoAmI == 0x68 || whoAmI == 0x70 || whoAmI == 0x71)) {
    return false;
  }

  // Wake up device (clear sleep bit)
  if (!i2cWrite8(REG_PWR_MGMT_1, 0x01)) {
    return false;
  }
  delay(100);

  // Gyro range +/-500 dps (FS_SEL = 1)
  if (!i2cWrite8(REG_GYRO_CONFIG, 0x08)) {
    return false;
  }

  // Accel range +/-8g (AFS_SEL = 2)
  if (!i2cWrite8(REG_ACCEL_CONFIG, 0x10)) {
    return false;
  }

  return true;
}

void setup() {
  Serial.begin(115200);
  delay(500);

  Serial.println("\nIMU Initialization...");
  setupSpeakerPwm();
  Wire.begin(SDA_PIN, SCL_PIN);
  Wire.setClock(400000);

  scanI2CBus();

  if (!initIMU()) {
    Serial.println("IMU init failed.");
    Serial.println("Expected WHO_AM_I: 0x68, 0x70, or 0x71");
    Serial.printf("Read WHO_AM_I at 0x68: 0x%02X\n", whoAmI);
    while (1) {
      delay(100);
    }
  }

  if (!calibrateReference()) {
    Serial.println("Calibration failed while reading IMU.");
    while (1) {
      delay(100);
    }
  }

  lastUpdateUs = micros();

  Serial.printf("IMU detected, WHO_AM_I = 0x%02X\n", whoAmI);
  float gWorldX = 0.0f;
  float gWorldY = 0.0f;
  mapMountedAxes(gravSx, gravSy, gravSz, &gWorldX, &gWorldY);
  Serial.printf("Gravity baseline (sensor): X=%.3f Y=%.3f Z=%.3f m/s^2\n", gravSx,
                gravSy, gravSz);
  Serial.printf("Gravity baseline (world): X=%.3f Y=%.3f m/s^2\n", gWorldX,
                gWorldY);
  Serial.println("==============================================");
  Serial.println("Touch GPIO4 (<30) => set current origin to 0,0");
  Serial.println("Y only: 2.5 cm = 1 semitone, y=0 => A4 (440 Hz)");
  Serial.println("  Y(cm)    Vy(m/s)   A_y(m/s^2)   Freq(Hz)");
  Serial.println("==============================================");
}

void loop() {
  float sAx, sAy, sAz, gX, gY, gZ, tempC;
  if (!readIMUSample(&sAx, &sAy, &sAz, &gX, &gY, &gZ, &tempC)) {
    Serial.println("Read error");
    delay(20);
    return;
  }

  gX -= gyroBiasX;
  gY -= gyroBiasY;
  gZ -= gyroBiasZ;

  float accelNorm = vecNorm3(sAx, sAy, sAz);
  float gravNorm = vecNorm3(gravSx, gravSy, gravSz);
  float gyroNorm = vecNorm3(gX, gY, gZ);

  bool likelyStill = (fabsf(accelNorm - gravNorm) < 0.20f) &&
                     (gyroNorm < STILL_GYRO_DPS);

  float gravAlpha = likelyStill ? GRAVITY_ALPHA_STILL : GRAVITY_ALPHA_MOVING;
  gravSx += gravAlpha * (sAx - gravSx);
  gravSy += gravAlpha * (sAy - gravSy);
  gravSz += gravAlpha * (sAz - gravSz);

  // Linear acceleration in sensor frame after gravity subtraction.
  float linSx = sAx - gravSx;
  float linSy = sAy - gravSy;
  float linSz = sAz - gravSz;

  // Then rotate to requested world frame (x horizontal, y height).
  float linAx = 0.0f;
  float linAy = 0.0f;
  mapMountedAxes(linSx, linSy, linSz, &linAx, &linAy);

  // Small deadband to reduce drift from sensor noise.
  if (fabsf(linAx) < ACCEL_DEADBAND_MPS2) {
    linAx = 0.0f;
  }
  if (fabsf(linAy) < ACCEL_DEADBAND_MPS2) {
    linAy = 0.0f;
  }

  uint32_t nowUs = micros();
  float dt = (nowUs - lastUpdateUs) / 1000000.0f;
  lastUpdateUs = nowUs;
  if (dt <= 0.0f || dt > 0.2f) {
    dt = 0.02f;
  }

  bool stationary = (fabsf(linAx) == 0.0f && fabsf(linAy) == 0.0f) &&
                    (gyroNorm < STILL_GYRO_DPS);
  if (stillFrames >= 2) {
    velX *= 0.85f;
    velY *= 0.85f;
  }
  if (stationary) {
    if (stillFrames < 255) {
      stillFrames++;
    }
    if (stillFrames >= STILL_FRAMES_TO_ZERO) {
      velX = 0.0f;
      velY = 0.0f;
    }
  } else {
    stillFrames = 0;
    velX += linAx * dt;
    velY += linAy * dt;
    velX *= VELOCITY_DAMPING;
    velY *= VELOCITY_DAMPING;
  }

  posX += velX * dt;
  posY += velY * dt;

  int touchValue = touchRead(TOUCH_PIN);
  bool touched = touchValue < TOUCH_THRESHOLD;
  if (touched && !wasTouched) {
    zeroPositionReference();
    Serial.println("Touch detected: origin reset to 0,0");
  }
  wasTouched = touched;

  float posYcm = posY * 100.0f;
  float frequencyHz = frequencyFromYcm(posYcm);
  if (fabsf(frequencyHz - lastFrequencyHz) >= 0.5f) {
    driveSpeakerFrequency(frequencyHz);
    lastFrequencyHz = frequencyHz;
  }

  Serial.printf("Y[%7.1f]  Vy[%6.2f]  Ay[%6.2f]  F[%7.2f]Hz  Tch[%3d]\n",
                posYcm, velY, linAy, frequencyHz, touchValue);

  delay(20);
}