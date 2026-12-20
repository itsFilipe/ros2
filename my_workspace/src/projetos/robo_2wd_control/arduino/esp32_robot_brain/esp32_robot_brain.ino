/**
 * esp32_robot_brain.ino (VERSÃO 2.3 — SOFT-START + RECONEXÃO REAL + DIAGNÓSTICO)
 *
 * Cérebro, Músculo e Odometria unificados no ESP32 usando micro-ROS via Wi-Fi!
 * - Rampa de aceleração (soft-start) para reduzir o pico de corrente dos motores
 * - Reconexão real ao micro_ros_agent (máquina de estados com ping) e ao Wi-Fi
 * - Imprime no Serial o MOTIVO do último reset (brownout? crash? watchdog?)
 * - LED azul: pisca rápido = procurando Wi-Fi | pisca lento = esperando agent
 *             aceso fixo = conectado ao ROS 2
 * - Controla diretamente a ponte H dupla TB6612FNG em fila reta (GPIOs 32..12)
 * - Lê os 2 sensores ópticos HC-20K (GPIOs 34 e 35) e publica em /wheel_encoders
 *
 * OBS: o detector de brownout NÃO é mais desligado. Com ele desligado o ESP32
 *      continua rodando com tensão insuficiente e pode travar "zumbi" (LED azul
 *      apagado, sem Wi-Fi). Um reset limpo + o motivo no Serial é muito melhor
 *      para diagnosticar. A correção de verdade é na alimentação (ver README).
 */

#include <Arduino.h>
#include <WiFi.h>
#include <esp_system.h>

#include <micro_ros_arduino.h>
#include <rcl/rcl.h>
#include <rclc/executor.h>
#include <rclc/rclc.h>
#include <rmw_microros/rmw_microros.h>
#include <geometry_msgs/msg/twist.h>
#include <stdio.h>

// ═══════════════════════════════════════════════════════════════════════════
//  ⚙️  CONFIGURAÇÕES DO WI-FI E ROS 2
// ═══════════════════════════════════════════════════════════════════════════
#define WIFI_SSID  "Gustavo"            // Seu Wi-Fi
#define WIFI_PASS  "29101998"           // Sua Senha
#define AGENT_IP   "192.168.18.9"       // IP do Ubuntu
#define AGENT_PORT 8888                 // Porta padrão do micro_ros_agent

#ifndef LED_BUILTIN
#define LED_BUILTIN 2                   // LED azul embutido do ESP32 (GPIO 2)
#endif

// ═══════════════════════════════════════════════════════════════════════════
//  🔌 PINAGEM DO DRIVER TB6612FNG NO ESP32 (FILA INDIANA RETA — SEM CRUZAR FIOS!)
// ═══════════════════════════════════════════════════════════════════════════
//   1º PWMA -> D32
//   2º AIN2 -> D33
//   3º AIN1 -> D25
//   4º STBY -> D26
//   5º BIN1 -> D27
//   6º BIN2 -> D14
//   7º PWMB -> D13  (pula o D12! O D12 é pino de strapping da tensão da Flash
//                    VDD_SDIO e pode travar o upload/boot com "Failed to
//                    communicate with the flash chip")
#define PWMA_PIN  32
#define AIN2_PIN  33
#define AIN1_PIN  25
#define STBY_PIN  26
#define BIN1_PIN  27
#define BIN2_PIN  14
#define PWMB_PIN  13

// ═══════════════════════════════════════════════════════════════════════════
//  🚗 LIMITES DE PWM E RAMPA (SOFT-START)
// ═══════════════════════════════════════════════════════════════════════════
// Motores TT amarelos são de 3–6 V. Com 2x 18650 (até 8.4 V) no VM:
//   PWM 180/255 * 8.4 V ≈ 5.9 V médio. Suba para 200–220 só depois de resolver
//   a alimentação (GND direto na bateria + capacitores).
const int PWM_MIN = 90;                 // abaixo disso o TT não vence o atrito
const int PWM_MAX = 180;
const int RAMP_PWM_PER_S = 600;         // 0 -> 180 em ~0.3 s (corta o pico de partida)

// ═══════════════════════════════════════════════════════════════════════════
//  📏 PINAGEM E CONSTANTES DOS ENCODERS ÓPTICOS HC-20K
// ═══════════════════════════════════════════════════════════════════════════
#define ENC_LEFT_PIN   34   // Pino D0 do HC-20K Esquerdo -> GPIO 34
#define ENC_RIGHT_PIN  35   // Pino D0 do HC-20K Direito  -> GPIO 35

#define AUX_3V3_LEFT   4    // Fornece 3.3V no pino D4 para o VCC do HC-20K Esquerdo
#define AUX_3V3_RIGHT  15   // Fornece 3.3V no pino D15 para o VCC do HC-20K Direito
#define AUX_GND_RIGHT  18   // Fornece GND (0V) no pino D18 para o GND do HC-20K Direito

const float PULSES_PER_REV   = 20.0f;
const float WHEEL_RADIUS_M   = 0.033f;
const float WHEEL_CIRCUMF_M  = 2.0f * PI * WHEEL_RADIUS_M;
const float WHEEL_BASE_M     = 0.170f;

volatile long enc_left_total_ticks  = 0;
volatile long enc_right_total_ticks = 0;
volatile unsigned long enc_left_delta_ticks  = 0;
volatile unsigned long enc_right_delta_ticks = 0;
volatile unsigned long last_isr_left_us  = 0;
volatile unsigned long last_isr_right_us = 0;
volatile int dir_left  = 1;
volatile int dir_right = 1;

// Failsafe: se ficar 1.5s sem receber comando do ROS 2, freia os motores
const unsigned long FAILSAFE_MS = 1500;
unsigned long last_cmd_time = 0;

// Rampa: o callback só define o ALVO; o loop() aproxima o PWM real aos poucos
int target_left_pwm  = 0;
int target_right_pwm = 0;
int current_left_pwm  = 0;
int current_right_pwm = 0;
unsigned long last_ramp_ms = 0;

// Se o Wi-Fi ficar fora por mais que isso, reinicia o ESP32 (último recurso)
const unsigned long WIFI_LOST_RESTART_MS = 30000;
unsigned long wifi_lost_since = 0;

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

enum AgentState { WAITING_AGENT, AGENT_AVAILABLE, AGENT_CONNECTED, AGENT_DISCONNECTED };
AgentState state = WAITING_AGENT;

#define RCCHECK(fn)     { rcl_ret_t temp_rc = fn; if ((temp_rc != RCL_RET_OK)) { return false; } }
#define RCSOFTCHECK(fn) { rcl_ret_t temp_rc = fn; if ((temp_rc != RCL_RET_OK)) { ; } }
#define EXECUTE_EVERY_N_MS(MS, X) do { \
  static int64_t init = -1; \
  if (init == -1) { init = uxr_millis(); } \
  if (uxr_millis() - init > MS) { X; init = uxr_millis(); } \
} while (0)

// ── Diagnóstico: motivo do último reset ───────────────────────────────────
const char * resetReasonStr(esp_reset_reason_t r) {
  switch (r) {
    case ESP_RST_POWERON:  return "POWERON (ligou normalmente)";
    case ESP_RST_BROWNOUT: return "BROWNOUT (TENSAO CAIU! problema de alimentacao)";
    case ESP_RST_PANIC:    return "PANIC (crash no software)";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:      return "WATCHDOG (travou)";
    case ESP_RST_SW:       return "SOFTWARE (ESP.restart)";
    case ESP_RST_EXT:      return "EXTERNO (botao EN)";
    case ESP_RST_DEEPSLEEP:return "DEEPSLEEP";
    default:               return "DESCONHECIDO";
  }
}

// ── Interrupções de Hardware dos Sensores HC-20K ──────────────────────────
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

// Para imediatamente (roda livre). Parar nunca gera pico de corrente.
void stopMotors() {
  target_left_pwm = target_right_pwm = 0;
  current_left_pwm = current_right_pwm = 0;
  setMotorLeft(0);
  setMotorRight(0);
}

// Aproxima "current" de "target" no máximo "step" por vez.
// - Reduzir velocidade é imediato (seguro, não puxa corrente)
// - Inverter o sentido passa primeiro por 0 (evita o pico de reversão)
// - Acelerar é gradual (soft-start)
int rampToward(int current, int target, int step) {
  if (target == 0) return 0;
  if (current != 0 && ((current > 0) != (target > 0))) return 0;
  if (abs(target) <= abs(current)) return target;
  int next = abs(current) + step;
  if (next > abs(target)) next = abs(target);
  return (target > 0) ? next : -next;
}

void updateMotorRamp() {
  unsigned long now = millis();
  unsigned long dt = now - last_ramp_ms;
  if (dt < 10) return;
  last_ramp_ms = now;

  int step = (int)((RAMP_PWM_PER_S * dt) / 1000UL);
  if (step < 1) step = 1;

  int new_left  = rampToward(current_left_pwm,  target_left_pwm,  step);
  int new_right = rampToward(current_right_pwm, target_right_pwm, step);

  if (new_left != current_left_pwm)   { current_left_pwm = new_left;   setMotorLeft(new_left); }
  if (new_right != current_right_pwm) { current_right_pwm = new_right; setMotorRight(new_right); }
}

// Converte -100..100 (%) em -PWM_MAX..PWM_MAX
int percentToPWM(int pct) {
  if (pct == 0) return 0;
  int pwm = map(abs(pct), 1, 100, PWM_MIN, PWM_MAX);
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

  int new_left  = percentToPWM(left_pct);
  int new_right = percentToPWM(right_pct);

  // Só imprime quando o alvo muda (Serial a 10 Hz atrapalha mais do que ajuda)
  if (new_left != target_left_pwm || new_right != target_right_pwm) {
    Serial.printf("Alvo PWM -> Esq: %d | Dir: %d\n", new_left, new_right);
  }
  target_left_pwm  = new_left;
  target_right_pwm = new_right;
  last_cmd_time = millis();
}

// ── Timer de Odometria (10 Hz = a cada 100 ms) ────────────────────────────
void odom_timer_callback(rcl_timer_t * timer, int64_t last_call_time)
{
  RCLC_UNUSED(last_call_time);
  if (timer == NULL) return;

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

  const float dt = 0.100f;
  float rps_left  = ((float)d_left  / PULSES_PER_REV) / dt * s_left;
  float rps_right = ((float)d_right / PULSES_PER_REV) / dt * s_right;

  odom_msg.linear.x  = ((rps_right + rps_left) * WHEEL_CIRCUMF_M) / 2.0f;
  odom_msg.angular.z = ((rps_right - rps_left) * WHEEL_CIRCUMF_M) / WHEEL_BASE_M;
  odom_msg.linear.y  = rps_left  * 60.0f;
  odom_msg.linear.z  = rps_right * 60.0f;
  odom_msg.angular.x = (double)total_left;
  odom_msg.angular.y = (double)total_right;

  RCSOFTCHECK(rcl_publish(&odom_publisher, &odom_msg, NULL));
}

// ── Criação / destruição das entidades micro-ROS (para poder reconectar) ──
bool create_entities()
{
  allocator = rcl_get_default_allocator();
  RCCHECK(rclc_support_init(&support, 0, NULL, &allocator));
  RCCHECK(rclc_node_init_default(&node, "esp32_robot_brain", "", &support));

  RCCHECK(rclc_subscription_init_default(
    &subscriber, &node,
    ROSIDL_GET_MSG_TYPE_SUPPORT(geometry_msgs, msg, Twist),
    "/cmd_vel"));

  RCCHECK(rclc_publisher_init_default(
    &odom_publisher, &node,
    ROSIDL_GET_MSG_TYPE_SUPPORT(geometry_msgs, msg, Twist),
    "/wheel_encoders"));

  RCCHECK(rclc_timer_init_default(&odom_timer, &support, RCL_MS_TO_NS(100), odom_timer_callback));

  executor = rclc_executor_get_zero_initialized_executor();
  RCCHECK(rclc_executor_init(&executor, &support.context, 2, &allocator));
  RCCHECK(rclc_executor_add_subscription(&executor, &subscriber, &cmd_msg, &cmd_vel_callback, ON_NEW_DATA));
  RCCHECK(rclc_executor_add_timer(&executor, &odom_timer));
  return true;
}

void destroy_entities()
{
  rmw_context_t * rmw_context = rcl_context_get_rmw_context(&support.context);
  (void) rmw_uros_set_context_entity_destroy_session_timeout(rmw_context, 0);

  RCSOFTCHECK(rcl_publisher_fini(&odom_publisher, &node));
  RCSOFTCHECK(rcl_subscription_fini(&subscriber, &node));
  RCSOFTCHECK(rcl_timer_fini(&odom_timer));
  RCSOFTCHECK(rclc_executor_fini(&executor));
  RCSOFTCHECK(rcl_node_fini(&node));
  RCSOFTCHECK(rclc_support_fini(&support));
}

// ── Wi-Fi: conecta piscando o LED (a função da lib travava com o LED apagado) ─
void connectWiFi()
{
  Serial.printf("Conectando ao Wi-Fi '%s'...\n", WIFI_SSID);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);

  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED) {
    digitalWrite(LED_BUILTIN, !digitalRead(LED_BUILTIN)); // pisca RÁPIDO = sem Wi-Fi
    delay(100);
    if (millis() - start > 20000) {
      Serial.println("Wi-Fi nao conectou em 20 s. Tentando de novo...");
      WiFi.disconnect();
      WiFi.begin(WIFI_SSID, WIFI_PASS);
      start = millis();
    }
  }
  Serial.printf("Wi-Fi conectado! IP: %s | RSSI: %d dBm\n",
                WiFi.localIP().toString().c_str(), WiFi.RSSI());

  // Mesmo que set_microros_wifi_transports(), mas sem chamar WiFi.begin de novo
  static struct micro_ros_agent_locator locator;
  locator.address.fromString(AGENT_IP);
  locator.port = AGENT_PORT;
  rmw_uros_set_custom_transport(
    false, (void *) &locator,
    arduino_wifi_transport_open,
    arduino_wifi_transport_close,
    arduino_wifi_transport_write,
    arduino_wifi_transport_read);
}

// ═══════════════════════════════════════════════════════════════════════════
void setup()
{
  Serial.begin(115200);
  delay(200);
  Serial.println();
  Serial.println("===== esp32_robot_brain v2.3 =====");
  Serial.printf("Motivo do ultimo reset: %s\n", resetReasonStr(esp_reset_reason()));

  // 1. Configura pinos do TB6612FNG (motores parados ANTES de habilitar STBY)
  pinMode(PWMA_PIN, OUTPUT);
  pinMode(AIN1_PIN, OUTPUT);
  pinMode(AIN2_PIN, OUTPUT);
  pinMode(PWMB_PIN, OUTPUT);
  pinMode(BIN1_PIN, OUTPUT);
  pinMode(BIN2_PIN, OUTPUT);
  pinMode(STBY_PIN, OUTPUT);

  stopMotors();
  digitalWrite(STBY_PIN, HIGH);

  // 2. Configura pinos dos sensores HC-20K
  pinMode(AUX_3V3_LEFT, OUTPUT);
  digitalWrite(AUX_3V3_LEFT, HIGH);
  pinMode(AUX_3V3_RIGHT, OUTPUT);
  digitalWrite(AUX_3V3_RIGHT, HIGH);
  pinMode(AUX_GND_RIGHT, OUTPUT);
  digitalWrite(AUX_GND_RIGHT, LOW);

  pinMode(ENC_LEFT_PIN, INPUT);
  pinMode(ENC_RIGHT_PIN, INPUT);
  attachInterrupt(digitalPinToInterrupt(ENC_LEFT_PIN), isr_enc_left, RISING);
  attachInterrupt(digitalPinToInterrupt(ENC_RIGHT_PIN), isr_enc_right, RISING);

  pinMode(LED_BUILTIN, OUTPUT);
  digitalWrite(LED_BUILTIN, LOW);

  // 3. Wi-Fi + transporte micro-ROS (a conexão ao agent é feita no loop)
  connectWiFi();
  state = WAITING_AGENT;
  Serial.printf("Procurando micro_ros_agent em %s:%d ...\n", AGENT_IP, AGENT_PORT);
}

// ═══════════════════════════════════════════════════════════════════════════
void loop()
{
  // ── Vigia do Wi-Fi ──
  if (WiFi.status() != WL_CONNECTED) {
    if (wifi_lost_since == 0) {
      wifi_lost_since = millis();
      Serial.println("Wi-Fi caiu! Parando motores e aguardando reconexao...");
      stopMotors();
    } else if (millis() - wifi_lost_since > WIFI_LOST_RESTART_MS) {
      Serial.println("Wi-Fi fora ha 30 s. Reiniciando o ESP32...");
      delay(100);
      ESP.restart();
    }
  } else if (wifi_lost_since != 0) {
    Serial.println("Wi-Fi voltou.");
    wifi_lost_since = 0;
  }

  // ── Máquina de estados do micro_ros_agent ──
  switch (state) {
    case WAITING_AGENT:
      EXECUTE_EVERY_N_MS(500, {
        digitalWrite(LED_BUILTIN, !digitalRead(LED_BUILTIN)); // pisca LENTO = sem agent
        state = (RMW_RET_OK == rmw_uros_ping_agent(100, 1)) ? AGENT_AVAILABLE : WAITING_AGENT;
      });
      break;

    case AGENT_AVAILABLE:
      if (create_entities()) {
        state = AGENT_CONNECTED;
        last_cmd_time = millis();
        digitalWrite(LED_BUILTIN, HIGH); // LED azul FIXO = conectado ao ROS 2
        Serial.println("CONECTADO AO ROS 2! Pronto para receber /cmd_vel!");
      } else {
        Serial.println("Falha ao criar entidades micro-ROS. Tentando de novo...");
        destroy_entities();
        state = WAITING_AGENT;
      }
      break;

    case AGENT_CONNECTED:
      EXECUTE_EVERY_N_MS(500, {
        state = (RMW_RET_OK == rmw_uros_ping_agent(100, 3)) ? AGENT_CONNECTED : AGENT_DISCONNECTED;
      });
      if (state == AGENT_CONNECTED) {
        RCSOFTCHECK(rclc_executor_spin_some(&executor, RCL_MS_TO_NS(10)));
      }
      break;

    case AGENT_DISCONNECTED:
      Serial.println("Perdeu o micro_ros_agent! Parando motores e reconectando...");
      stopMotors();
      digitalWrite(LED_BUILTIN, LOW);
      destroy_entities();
      state = WAITING_AGENT;
      break;
  }

  // ── Failsafe: sem comando recente (ou sem conexão) => motores parados ──
  if (state != AGENT_CONNECTED || millis() - last_cmd_time > FAILSAFE_MS) {
    if (target_left_pwm != 0 || target_right_pwm != 0 ||
        current_left_pwm != 0 || current_right_pwm != 0) {
      stopMotors();
    }
  }

  updateMotorRamp();
  delay(5);
}
