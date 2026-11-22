/**
 * esp32_robot_brain.ino (VERSÃO 2.1 — ESP32 + TB6612FNG + 2x ENCODERS HC-20K)
 *
 * Cérebro, Músculo e Odometria unificados no ESP32 usando micro-ROS via Wi-Fi!
 * - Recebe comandos de velocidade em /cmd_vel (geometry_msgs/msg/Twist)
 * - Controla diretamente a ponte H dupla TB6612FNG via PWM
 * - Lê os 2 sensores ópticos HC-20K (discos de 20 furos) por interrupção
 * - Publica a odometria e velocidades reais das rodas em /wheel_encoders (10 Hz)
 */

#include <Arduino.h>
#include <WiFi.h>

#include <micro_ros_arduino.h>
#include <rcl/rcl.h>
#include <rclc/executor.h>
#include <rclc/rclc.h>
#include <geometry_msgs/msg/twist.h>
#include <stdio.h>

// ═══════════════════════════════════════════════════════════════════════════
//  ⚙️  CONFIGURAÇÕES DO WI-FI E ROS 2
// ═══════════════════════════════════════════════════════════════════════════
#define WIFI_SSID  "Gustavo"            // Seu Wi-Fi
#define WIFI_PASS  "29101998"           // Sua Senha
#define AGENT_IP   "192.168.18.9"       // IP do Ubuntu
#define AGENT_PORT 8888                 // Porta padrão do micro_ros_agent

// ═══════════════════════════════════════════════════════════════════════════
//  🔌 PINAGEM DO DRIVER TB6612FNG NO ESP32
// ═══════════════════════════════════════════════════════════════════════════
// Canal A -> Motor Esquerdo (ligado em AO1 e AO2)
#define PWMA_PIN  25
#define AIN1_PIN  26
#define AIN2_PIN  27

// Canal B -> Motor Direito (ligado em BO1 e BO2)
#define BIN1_PIN  33
#define BIN2_PIN  32
#define PWMB_PIN  14

// Pino Standby do TB6612FNG (HIGH = Habilita os motores)
#define STBY_PIN  13

// ═══════════════════════════════════════════════════════════════════════════
//  📏 PINAGEM E CONSTANTES DOS ENCODERS ÓPTICOS HC-20K
// ═══════════════════════════════════════════════════════════════════════════
#define ENC_LEFT_PIN   34   // Pino D0 do HC-20K Esquerdo -> GPIO 34
#define ENC_RIGHT_PIN  35   // Pino D0 do HC-20K Direito  -> GPIO 35

// Pinos auxiliares que fornecem 3.3V extras caso você não queira soldar
// emenda em "Y" no pino 3V3 (cada HC-20K consome apenas ~10mA)
#define AUX_3V3_LEFT   4    // Pode ligar o VCC do HC-20K Esquerdo no D4 (ou no 3V3)
#define AUX_3V3_RIGHT  15   // Pode ligar o VCC do HC-20K Direito  no D15 (ou no 3V3)

// Geometria física do robô (mesmas medidas do robo_2wd.urdf)
const float PULSES_PER_REV   = 20.0f;   // Disco de 20 furos
const float WHEEL_RADIUS_M   = 0.033f;  // Raio da roda = 3.3 cm
const float WHEEL_CIRCUMF_M  = 2.0f * PI * WHEEL_RADIUS_M; // ~0.2073 metros por volta
const float WHEEL_BASE_M     = 0.170f;  // Distância entre as 2 rodas = 17 cm

// Variáveis voláteis alteradas dentro das interrupções (ISR)
volatile long enc_left_total_ticks  = 0;
volatile long enc_right_total_ticks = 0;
volatile unsigned long enc_left_delta_ticks  = 0;
volatile unsigned long enc_right_delta_ticks = 0;
volatile unsigned long last_isr_left_us  = 0;
volatile unsigned long last_isr_right_us = 0;
volatile int dir_left  = 1; // +1 frente, -1 ré
volatile int dir_right = 1;

// Failsafe: se ficar 1.5s sem receber comando do ROS 2, freia os motores
const unsigned long FAILSAFE_MS = 1500;
unsigned long last_cmd_time = 0;
bool motors_active = false;

// ═══════════════════════════════════════════════════════════════════════════
//  Variáveis do micro-ROS
// ═══════════════════════════════════════════════════════════════════════════
rcl_subscription_t subscriber;
rcl_publisher_t odom_publisher;
rcl_timer_t odom_timer;
geometry_msgs__msg__Twist cmd_msg;
geometry_msgs__msg__Twist odom_msg;
rclc_executor_t executor;
rclc_support_t support;
rcl_allocator_t allocator;
rcl_node_t node;

#define RCCHECK(fn) { rcl_ret_t temp_rc = fn; if((temp_rc != RCL_RET_OK)){error_loop();}}
#define RCSOFTCHECK(fn) { rcl_ret_t temp_rc = fn; if((temp_rc != RCL_RET_OK)){;}}

// ── Interrupções de Hardware dos Sensores HC-20K ──────────────────────────
// Filtro de debounce de 1500 us (1.5 ms) para ignorar ruídos elétricos do motor
void IRAM_ATTR isr_enc_left() {
  unsigned long now_us = micros();
  if (now_us - last_isr_left_us > 1500) {
    enc_left_delta_ticks++;
    enc_left_total_ticks += dir_left;
    last_isr_left_us = now_us;
  }
}

void IRAM_ATTR isr_enc_right() {
  unsigned long now_us = micros();
  if (now_us - last_isr_right_us > 1500) {
    enc_right_delta_ticks++;
    enc_right_total_ticks += dir_right;
    last_isr_right_us = now_us;
  }
}

// ── Funções de Controle Direto do TB6612FNG ──────────────────────────────
void setMotorLeft(int pwm) {
  pwm = constrain(pwm, -255, 255);
  if (pwm > 0) {
    dir_left = 1;
    digitalWrite(AIN1_PIN, HIGH);
    digitalWrite(AIN2_PIN, LOW);
    analogWrite(PWMA_PIN, pwm);
  } else if (pwm < 0) {
    dir_left = -1;
    digitalWrite(AIN1_PIN, LOW);
    digitalWrite(AIN2_PIN, HIGH);
    analogWrite(PWMA_PIN, -pwm);
  } else {
    digitalWrite(AIN1_PIN, LOW);
    digitalWrite(AIN2_PIN, LOW);
    analogWrite(PWMA_PIN, 0);
  }
}

void setMotorRight(int pwm) {
  pwm = constrain(pwm, -255, 255);
  if (pwm > 0) {
    dir_right = 1;
    digitalWrite(BIN1_PIN, HIGH);
    digitalWrite(BIN2_PIN, LOW);
    analogWrite(PWMB_PIN, pwm);
  } else if (pwm < 0) {
    dir_right = -1;
    digitalWrite(BIN1_PIN, LOW);
    digitalWrite(BIN2_PIN, HIGH);
    analogWrite(PWMB_PIN, -pwm);
  } else {
    digitalWrite(BIN1_PIN, LOW);
    digitalWrite(BIN2_PIN, LOW);
    analogWrite(PWMB_PIN, 0);
  }
}

void stopMotors() {
  setMotorLeft(0);
  setMotorRight(0);
  motors_active = false;
}

void error_loop() {
  stopMotors();
  while (1) {
    digitalWrite(LED_BUILTIN, !digitalRead(LED_BUILTIN));
    delay(100);
  }
}

// Converte -100..100 (%) em -255..255 (PWM do TB6612FNG)
int percentToPWM(int pct) {
  if (pct == 0) return 0;
  int pwm = map(abs(pct), 1, 100, 90, 255);
  return (pct > 0) ? pwm : -pwm;
}

// ── Callback do Tópico /cmd_vel ───────────────────────────────────────────
void cmd_vel_callback(const void * msgin)
{
  const geometry_msgs__msg__Twist * twist_msg = (const geometry_msgs__msg__Twist *)msgin;

  const float speed_scale = 100.0f;
  int left_pct  = (int)((twist_msg->linear.x - twist_msg->angular.z) * speed_scale);
  int right_pct = (int)((twist_msg->linear.x + twist_msg->angular.z) * speed_scale);

  left_pct  = constrain(left_pct, -100, 100);
  right_pct = constrain(right_pct, -100, 100);

  int left_pwm  = percentToPWM(left_pct);
  int right_pwm = percentToPWM(right_pct);

  setMotorLeft(left_pwm);
  setMotorRight(right_pwm);

  last_cmd_time = millis();
  motors_active = (left_pwm != 0 || right_pwm != 0);

  digitalWrite(LED_BUILTIN, !digitalRead(LED_BUILTIN));
  Serial.printf("PWM -> Esq: %d | Dir: %d\n", left_pwm, right_pwm);
}

// ── Timer de Odometria (10 Hz = a cada 100 ms) ────────────────────────────
// Calcula RPM, m/s e publica em /wheel_encoders:
//   linear.x  = Velocidade linear do robô (m/s)
//   angular.z = Velocidade angular do robô (rad/s)
//   linear.y  = RPM da roda esquerda
//   linear.z  = RPM da roda direita
//   angular.x = Total de pulsos acumulados (Roda Esquerda)
//   angular.y = Total de pulsos acumulados (Roda Direita)
void odom_timer_callback(rcl_timer_t * timer, int64_t last_call_time)
{
  RCLC_UNUSED(last_call_time);
  if (timer == NULL) return;

  // Lê e zera os contadores delta de forma atômica
  noInterrupts();
  unsigned long d_left  = enc_left_delta_ticks;
  unsigned long d_right = enc_right_delta_ticks;
  enc_left_delta_ticks  = 0;
  enc_right_delta_ticks = 0;
  long total_left  = enc_left_total_ticks;
  long total_right = enc_right_total_ticks;
  int s_left  = dir_left;
  int s_right = dir_right;
  interrupts();

  const float dt = 0.100f; // 100 ms = 0.1 s

  // Revoluções por segundo (RPS) e por minuto (RPM) com sinal de direção
  float rps_left  = ((float)d_left  / PULSES_PER_REV) / dt * s_left;
  float rps_right = ((float)d_right / PULSES_PER_REV) / dt * s_right;

  float rpm_left  = rps_left  * 60.0f;
  float rpm_right = rps_right * 60.0f;

  // Velocidade linear de cada roda em m/s
  float v_left  = rps_left  * WHEEL_CIRCUMF_M;
  float v_right = rps_right * WHEEL_CIRCUMF_M;

  // Cinemática Diferencial Direta (velocidade do centro do robô)
  float v_linear  = (v_right + v_left) / 2.0f;
  float v_angular = (v_right - v_left) / WHEEL_BASE_M;

  odom_msg.linear.x  = v_linear;
  odom_msg.angular.z = v_angular;
  odom_msg.linear.y  = rpm_left;
  odom_msg.linear.z  = rpm_right;
  odom_msg.angular.x = (double)total_left;
  odom_msg.angular.y = (double)total_right;

  RCSOFTCHECK(rcl_publish(&odom_publisher, &odom_msg, NULL));
}

// ═══════════════════════════════════════════════════════════════════════════
void setup()
{
  Serial.begin(115200);

  // 1. Configura pinos do TB6612FNG
  pinMode(PWMA_PIN, OUTPUT);
  pinMode(AIN1_PIN, OUTPUT);
  pinMode(AIN2_PIN, OUTPUT);
  pinMode(PWMB_PIN, OUTPUT);
  pinMode(BIN1_PIN, OUTPUT);
  pinMode(BIN2_PIN, OUTPUT);
  pinMode(STBY_PIN, OUTPUT);

  stopMotors();
  digitalWrite(STBY_PIN, HIGH);

  // 2. Configura pinos 3.3V auxiliares e interrupções dos sensores HC-20K
  pinMode(AUX_3V3_LEFT, OUTPUT);
  digitalWrite(AUX_3V3_LEFT, HIGH);
  pinMode(AUX_3V3_RIGHT, OUTPUT);
  digitalWrite(AUX_3V3_RIGHT, HIGH);

  pinMode(ENC_LEFT_PIN, INPUT);
  pinMode(ENC_RIGHT_PIN, INPUT);
  attachInterrupt(digitalPinToInterrupt(ENC_LEFT_PIN), isr_enc_left, RISING);
  attachInterrupt(digitalPinToInterrupt(ENC_RIGHT_PIN), isr_enc_right, RISING);

  pinMode(LED_BUILTIN, OUTPUT);
  digitalWrite(LED_BUILTIN, LOW);

  // ── Conecta no Wi-Fi ────────────────────────────────────────────────────
  Serial.println("Conectando ao Wi-Fi...");
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.printf("\nWi-Fi conectado! IP: %s\n", WiFi.localIP().toString().c_str());

  // ── Configura micro-ROS ─────────────────────────────────────────────────
  set_microros_wifi_transports(WIFI_SSID, WIFI_PASS, AGENT_IP, AGENT_PORT);
  delay(2000);

  allocator = rcl_get_default_allocator();
  RCCHECK(rclc_support_init(&support, 0, NULL, &allocator));
  RCCHECK(rclc_node_init_default(&node, "esp32_robot_brain", "", &support));

  // Subscriber em /cmd_vel
  RCCHECK(rclc_subscription_init_default(
    &subscriber,
    &node,
    ROSIDL_GET_MSG_TYPE_SUPPORT(geometry_msgs, msg, Twist),
    "/cmd_vel"
  ));

  // Publisher de Odometria dos Encoders HC-20K em /wheel_encoders
  RCCHECK(rclc_publisher_init_default(
    &odom_publisher,
    &node,
    ROSIDL_GET_MSG_TYPE_SUPPORT(geometry_msgs, msg, Twist),
    "/wheel_encoders"
  ));

  // Timer de 100ms (10 Hz) para publicar a leitura dos encoders
  RCCHECK(rclc_timer_init_default(
    &odom_timer,
    &support,
    RCL_MS_TO_NS(100),
    odom_timer_callback
  ));

  // Executor com 2 handles (1 subscriber + 1 timer)
  RCCHECK(rclc_executor_init(&executor, &support.context, 2, &allocator));
  RCCHECK(rclc_executor_add_subscription(&executor, &subscriber, &cmd_msg, &cmd_vel_callback, ON_NEW_DATA));
  RCCHECK(rclc_executor_add_timer(&executor, &odom_timer));

  Serial.println("ESP32 + TB6612FNG + 2x HC-20K pronto!");
  digitalWrite(LED_BUILTIN, HIGH);
}

// ═══════════════════════════════════════════════════════════════════════════
void loop()
{
  RCSOFTCHECK(rclc_executor_spin_some(&executor, RCL_MS_TO_NS(10)));

  // Failsafe de segurança no próprio ESP32
  if (motors_active && (millis() - last_cmd_time > FAILSAFE_MS)) {
    stopMotors();
    Serial.println("Failsafe acionado: motores parados por inatividade.");
  }

  delay(10);
}
