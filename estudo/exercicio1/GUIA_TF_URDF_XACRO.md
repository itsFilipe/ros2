# Guia de Estudo Completo: TF, URDF e Xacro no ROS 2 🤖

Este documento resume passo a passo toda a base de **TF (`tf2`)**, **URDF** e **Xacro** no ROS 2, além de explicar como essa estrutura se conecta ao **Gazebo** e aos seus **Nodes (código de controle)** para formar um sistema robótico completo.

---

## 🗺️ Visão Geral: Onde o URDF e o TF entram na criação de um Robô?

Criar um robô no ROS 2 segue uma sequência lógica de **4 etapas**:

```mermaid
flowchart LR
    A["1. Estrutura (URDF / Xacro)<br/>Desenho 3D, Colisão, Massa e Juntas"] --> B["2. Estado e Espaço (TF)<br/>robot_state_publisher calcula onde cada peça está"]
    B --> C["3. Simulação / Hardware<br/>Gazebo (física + sensores) ou Motores Reais (ros2_control)"]
    C --> D["4. Inteligência (Seus Nodes ROS 2)<br/>Lê sensores, calcula rotas e envia velocidades (/cmd_vel)"]
```

1. **Etapa 1 — A Estrutura Física (`URDF` / `Xacro`):** É o que acabamos de construir! Criamos o "corpo" do robô: quais peças existem (`<link>`), qual o peso/colisão delas, e onde ficam os motores/juntas (`<joint>`).
2. **Etapa 2 — A Consciência Espacial (`TF` + `robot_state_publisher`):** Transforma o arquivo URDF em coordenadas 3D vivas no ROS 2 para que qualquer programa saiba onde estão as rodas, sensores e câmeras em tempo real.
3. **Etapa 3 — A Simulação (`Gazebo`) ou Hardware Real (`ros2_control`):** Colocamos esse URDF no mundo físico do Gazebo (ou ligamos nos motores e sensores reais), para que as juntas obedeçam a comandos de velocidade e os sensores enviem dados.
4. **Etapa 4 — O Cérebro (Seus Nodes em Python/C++):** Você cria nós no ROS 2 que leem os tópicos dos sensores (ex: `/scan` do LiDAR, `/camera/image_raw`) + a árvore de `/tf`, tomam decisões e publicam comandos de velocidade (ex: no tópico `/cmd_vel`) para fazer as juntas girarem!

---

## 🌍 Simulação vs. Mundo Real: O URDF e o TF ainda são usados no Robô Físico?

**SIM! O mesmo arquivo `.urdf.xacro` e a mesma árvore de TF rodam dentro do robô real (no Raspberry Pi / Jetson)!**

O maior poder do ROS 2 é que **o seu código de inteligência, o URDF e o TF não mudam nada** entre o simulador e a vida real.
Por quê? Porque o computador do robô real é "cego" em relação ao próprio corpo: ele não sabe sozinho que você parafusou o LiDAR 12 cm para frente e 7 cm para cima do centro das rodas. **É o seu arquivo URDF que conta para o robô real qual é o tamanho do chassi dele, qual o raio das rodas e onde cada sensor foi parafusado!**

Veja o que muda (e o que **não** muda) quando você sai do PC e vai para a bancada:

| Componente | No Teste Rápido (RViz2) | Na Simulação (Gazebo) | No Robô Real (Físico) |
| :--- | :--- | :--- | :--- |
| **Arquivo `.urdf.xacro`** | O mesmo arquivo | O mesmo arquivo | **O mesmo arquivo!** (com as medidas reais tiradas na régua/paquímetro) |
| **`robot_state_publisher` (TF)** | Roda igual | Roda igual | **Roda igual!** |
| **Quem diz o ângulo das rodas (`/joint_states`)?** | Você mexendo nas barrinhas do `joint_state_publisher_gui` | O motor de física do **Gazebo** | Os **Encoders** dos motores reais (lidos por um ESP32/Arduino via USB/Serial ou `ros2_control`) |
| **Quem gira as rodas quando você envia `/cmd_vel`?** | Ninguém | Plugin do Gazebo gira as rodas 3D | Um nó Driver / `ros2_control` manda PWM para a Ponte H dos motores reais |
| **Quem envia o laser (`/scan`) no frame `laser_link`?** | Ninguém | Plugin de raio laser do Gazebo | O driver do LiDAR real plugado no USB (ex: `rplidar_ros`) |

> **Cena clássica no Mundo Real:** Quando seu robô físico está ligado com encoders nas rodas e você abre o RViz2 no seu notebook: **se você levantar o robô real e girar a roda física dele com a sua mão, você vê a roda 3D do seu URDF girando ao vivo na tela do computador!** Isso acontece porque o encoder manda o giro para `/joint_states` $\rightarrow$ o `robot_state_publisher` lê o URDF e atualiza o `/tf` $\rightarrow$ o RViz2 mostra!

---

## Passo 1: Sistemas de Coordenadas (Frames) e Eixos no ROS 2

No ROS 2, cada ponto de referência com 3 eixos (**X**, **Y**, **Z**) é chamado de **Frame** (Referencial).
Seguindo a convenção oficial (*REP-103* - Regra da Mão Direita):

| Eixo | Cor no RViz2 | Direção no Robô | Rotação Associada (`rpy`) | Unidade |
| :--- | :--- | :--- | :--- | :--- |
| **X** | 🔴 **Vermelho** | **Para Frente** (*Forward*) | **Roll** (inclinar para os lados) | Metros (`m`) / Radianos (`rad`) |
| **Y** | 🟢 **Verde** | **Para a Esquerda** (*Left*) | **Pitch** (olhar para cima/baixo) | Metros (`m`) / Radianos (`rad`) |
| **Z** | 🔵 **Azul** | **Para Cima** (*Up*) | **Yaw** (virar para esquerda/direita) | Metros (`m`) / Radianos (`rad`) |

### Exemplos práticos de Posição (`xyz`):
* `x = 0.15` $\rightarrow$ 15 cm para **frente** | `x = -0.15` $\rightarrow$ 15 cm para **trás**
* `y = 0.15` $\rightarrow$ 15 cm para a **esquerda** | `y = -0.15` $\rightarrow$ 15 cm para a **direita**
* `z = 0.10` $\rightarrow$ 10 cm para **cima** | `z = -0.05` $\rightarrow$ 5 cm para **baixo**

### Conversão rápida de Graus para Radianos:
* $90^\circ = \frac{\pi}{2} \approx 1.5708\text{ rad}$
* $180^\circ = \pi \approx 3.1416\text{ rad}$

---

## Passo 2: O que é TF (`tf2`) e a Árvore de Transformações?

O **TF** é o sistema do ROS 2 que rastreia onde cada Frame está em relação aos outros ao longo do tempo e faz toda a trigonometria automaticamente.

### Regras da Árvore de TF:
1. **Hierarquia Pai $\rightarrow$ Filho:** Todo frame filho se move junto com o seu frame pai (ex: se a `camera_link` é filha da `torre_link`, e a `torre_link` é filha do `base_link`, quando o chassi anda ou a torre gira, a câmera vai junto!).
2. **Um Filho só pode ter UM único Pai:** Mas um Pai pode ter vários Filhos.
3. **`base_footprint` vs `base_link`:**
   * `base_footprint`: Frame invisível no nível do chão (`z = 0`), como a sombra do centro do robô.
   * `base_link`: O centro do chassi do robô (elevado acima do chão pela altura das rodas).

### Tipos de TF no ROS 2:
* **Estática (`/tf_static`):** Peças que não se movem entre si (juntas `fixed`, como um LiDAR parafusado no chassi).
* **Dinâmica (`/tf`):** Peças que se movem com o tempo (juntas `continuous`, `revolute`, `prismatic`, ou o robô andando pelo mapa `odom` $\rightarrow$ `base_footprint`).

---

## Passo 3: Do TF para o URDF (`<link>` e `<joint>`)

O **URDF** é um arquivo XML que descreve a estrutura física do robô usando apenas 2 blocos principais:

### 1. `<link>` (A Peça Rígida)
Representa a peça física em si (chassi, roda, sensor). Possui até 3 sub-blocos:
* `<visual>`: Como a peça é desenhada na tela (`<box>`, `<cylinder>`, `<sphere>` ou malha 3D `<mesh>`).
* `<collision>`: O volume físico usado pelo simulador (Gazebo) para detectar batidas no chão e nas paredes.
* `<inertial>`: A massa (`<mass>`) em kg e a matriz de inércia (`<inertia>`) para cálculos de física no Gazebo.

### 2. `<joint>` (A Junta / Motor / Conexão)
É a conexão que une um **Link Pai (`<parent>`)** a um **Link Filho (`<child>`)**. **É a `<joint>` que cria o TF!**

#### Tipos de `<joint>`:
* `fixed`: Peça colada/parafusada (não se move).
* `continuous`: Rolamento/motor sem fim que gira $360^\circ$ livremente (usado em **rodas**). Precisa da tag `<axis xyz="..."/>`.
* `revolute`: Motor/servo que gira, mas tem limite de ângulo (usado em **braços robóticos, garras, pescoço de câmera**). Precisa de `<axis>` e `<limit lower="..." upper="..." effort="..." velocity="..."/>`.
* `prismatic`: Movimento linear em linha reta com limites (usado em **elevadores, pistões lineares**).

---

## 💡 As 2 Dúvidas Clássicas (Revisão Importante!)

### Dúvida A: De quem é o `<origin>` dentro da `<joint>`?
```xml
<joint name="roda_esquerda_joint" type="continuous">
  <parent link="base_link"/>
  <child link="roda_esquerda_link"/>
  <origin xyz="-0.10 0.15 -0.03" rpy="0 0 0"/>
  <axis xyz="0 1 0"/>
</joint>
```
O `<origin>` dentro da `<joint>` define **onde nasce o Frame (TF) do Filho (`roda_esquerda_link`) medido a partir do centro do Pai (`base_link`)**.
Ou seja: *"Saindo do centro do `base_link`, ande `-0.10m` em X (trás), `+0.15m` em Y (esquerda) e `-0.03m` em Z (baixo). Instale o eixo da roda aí!"*

### Dúvida B: Quem gira de verdade? A `<joint>`, o `TF` ou o `<link>`?
É um efeito dominó:
1. A **`<joint>`** é o motor/rolamento que gira em torno do eixo definido em `<axis xyz="0 1 0"/>`.
2. Isso faz o **Frame (TF) do Filho** girar.
3. E como o desenho 3D do **`<link>`** está preso no seu próprio TF, **a peça gira junto!**

> **Dica do Cilindro (Roda):** No URDF, todo cilindro nasce "em pé" (alinhado no eixo Z). Para deitá-lo como um pneu sem entortar os eixos do TF da roda, colocamos `<origin xyz="0 0 0" rpy="1.5708 0 0"/>` **dentro do `<visual>` e `<collision>` do `<link>`**, e deixamos `rpy="0 0 0"` na `<joint>`!

---

## Passo 4: Xacro — URDF com Superpoderes (`.urdf.xacro`)

Para não repetir código e não espalhar números fixos pelo arquivo, usamos o **Xacro**:

1. **Variáveis (`<xacro:property>`):**
   ```xml
   <xacro:property name="chassi_larg" value="0.26"/>
   ```
2. **Matemática e Constantes (`${...}` e `pi`):**
   ```xml
   <origin xyz="0 0 0" rpy="${pi/2} 0 0"/>
   ```
3. **Macros (`<xacro:macro>`) — Funções que geram Links e Joints:**
   ```xml
   <xacro:macro name="criar_roda" params="prefixo lado">
     <link name="roda_${prefixo}_link"> ... </link>
     <joint name="roda_${prefixo}_joint" type="continuous">
       <parent link="base_link"/>
       <child link="roda_${prefixo}_link"/>
       <origin xyz="-0.10 ${lado * (chassi_larg/2 + roda_larg/2)} -0.03" rpy="0 0 0"/>
       <axis xyz="0 1 0"/>
     </joint>
   </xacro:macro>

   <!-- Chamando a macro para criar as duas rodas: -->
   <xacro:criar_roda prefixo="esquerda" lado="1"/>
   <xacro:criar_roda prefixo="direita"  lado="-1"/>
   ```

---

## 🛠️ Comandos Úteis de Terminal para o seu Dia a Dia

### 1. Visualizar o robô rapidamente no RViz2 (com barras para mexer as juntas)
```bash
ros2 launch urdf_tutorial display.launch.py model:=/home/filipe/Desktop/ros2/estudo/meu_robo.urdf.xacro
```

### 2. Ver o código URDF puro gerado pelo Xacro
```bash
xacro /home/filipe/Desktop/ros2/estudo/meu_robo.urdf.xacro
```

### 3. Consultar a distância/rotação entre dois Frames em tempo real (`tf2_echo`)
```bash
ros2 run tf2_ros tf2_echo base_footprint laser_link
```
*(Ou entre `base_link` e `camera_link` enquanto mexe a barrinha da câmera!)*

### 4. Gerar o PDF com o diagrama completo da sua Árvore de TF (`view_frames`)
```bash
ros2 run tf2_tools view_frames
```

---

## 📂 Arquivos deste Repositório de Estudo
* [`meu_robo.urdf`](./meu_robo.urdf): Nosso primeiro robô escrito em URDF puro (com chassi, 2 rodas contínuas, rodinha boba, LiDAR fixo e câmera com junta `revolute`).
* [`meu_robo.urdf.xacro`](./meu_robo.urdf.xacro): O mesmo robô refatorado com variáveis, expressões matemáticas `${...}` e macro para criação das rodas.
* [`src/meu_robo_description/`](./src/meu_robo_description/): Nosso **Pacote ROS 2 completo**, contendo:
  * [`urdf/inercia_macros.xacro`](./src/meu_robo_description/urdf/inercia_macros.xacro): Macros com as fórmulas físicas de inércia para Caixa, Cilindro e Esfera.
  * [`urdf/gazebo.xacro`](./src/meu_robo_description/urdf/gazebo.xacro): Plugins do Gazebo Harmonic (`DiffDrive` e `JointStatePublisher`) e configuração de atrito das rodas.
  * [`urdf/meu_robo.urdf.xacro`](./src/meu_robo_description/urdf/meu_robo.urdf.xacro): O robô completo com `<visual>`, `<collision>`, `<inertial>` e plugins do Gazebo.
  * [`launch/display.launch.py`](./src/meu_robo_description/launch/display.launch.py): Inicia o robô com a janelinha manual (`joint_state_publisher_gui`) e o RViz2 pré-configurado.
  * [`launch/autonomo.launch.py`](./src/meu_robo_description/launch/autonomo.launch.py): Inicia o robô controlado pelo nosso próprio Node em Python (`controlador_juntas.py`).
  * [`launch/gazebo.launch.py`](./src/meu_robo_description/launch/gazebo.launch.py): Inicia o **Gazebo Harmonic** (`ros_gz_sim`), dá spawn no robô, abre a ponte `ros_gz_bridge` e sincroniza com o **RViz2**!
  * [`meu_robo_description/controlador_juntas.py`](./src/meu_robo_description/meu_robo_description/controlador_juntas.py): Nosso nó em Python que publica `/joint_states`, publica a TF dinâmica (`odom` $\rightarrow$ `base_footprint`) e lê a posição da câmera (`odom` $\rightarrow$ `camera_link`).
  * [`meu_robo_description/piloto_automatico.py`](./src/meu_robo_description/meu_robo_description/piloto_automatico.py): Nó em Python que envia velocidades no tópico `/cmd_vel` para dirigir o robô na física do Gazebo!

---

## 🧠 Caderno de Desafios de Engenharia (Mão na Massa!)

Para fixar de verdade **URDF, Xacro e TF**, tente resolver estes 4 desafios editando você mesmo os arquivos do pacote `src/meu_robo_description/`:

### 🛠️ Missão 1 (Xacro e Macros): Transformar o robô de 2 rodas em 4 rodas (4WD)
* **Onde editar:** [`src/meu_robo_description/urdf/meu_robo.urdf.xacro`](./src/meu_robo_description/urdf/meu_robo.urdf.xacro)
* **O problema atual:** Na linha 50, a macro `<xacro:macro name="criar_roda" params="prefixo lado">` tem a posição X da roda travada em `-0.10` (`<origin xyz="-0.10 ..."/>`).
* **Seu objetivo:**
  1. Adicione um 3º parâmetro na macro (ex: `params="prefixo lado pos_x"`).
  2. Use `${pos_x}` no lugar do `-0.10` dentro do `<origin>` da `<joint>` da roda.
  3. Remova (ou comente) a `rodinha_boba_link` e a `rodinha_boba_joint`.
  4. Chame a macro 4 vezes para criar:
     * `dianteira_esquerda` (`pos_x="0.12"`)
     * `dianteira_direita` (`pos_x="0.12"`)
     * `traseira_esquerda` (`pos_x="-0.12"`)
     * `traseira_direita` (`pos_x="-0.12"`)
  5. Teste com `ros2 launch meu_robo_description display.launch.py`!

### 🛠️ Missão 2 (Junta `prismatic` e Árvore de TF): Criar um Elevador / Mastro Telescópico para a Câmera
* **Onde editar:** [`src/meu_robo_description/urdf/meu_robo.urdf.xacro`](./src/meu_robo_description/urdf/meu_robo.urdf.xacro)
* **Seu objetivo:**
  1. Crie um novo `<link name="mastro_link">` (um cilindro fino de raio `0.015` e comprimento `0.20`).
  2. Conecte o `mastro_link` como filho do `base_link` usando uma junta deslizante **`type="prismatic"`** que se move no eixo Z (`<axis xyz="0 0 1"/>`) com limite de `lower="0.0"` até `upper="0.15"`.
  3. Mude o `<parent>` da junta `pescoco_camera_joint` para que a câmera agora seja filha do **`mastro_link`** (no topo dele) em vez do `laser_link`!
  4. Abra no `display.launch.py` e veja a câmera subindo e descendo com o elevador enquanto ainda consegue girar para os lados!

### 🛠️ Missão 3 (Cadeia Cinemática de TF): Mini Braço Robótico de 2 Graus de Liberdade
* **Onde editar:** [`src/meu_robo_description/urdf/meu_robo.urdf.xacro`](./src/meu_robo_description/urdf/meu_robo.urdf.xacro)
* **Seu objetivo:**
  1. Adicione na frente do chassi (`x = 0.18`) um braço com 2 elos (`braco_link` e `antebraco_link`).
  2. A junta do ombro (`ombro_joint`) liga `base_link` $\rightarrow$ `braco_link` e gira no eixo Y (`<axis xyz="0 1 0"/>`, `type="revolute"`).
  3. A junta do cotovelo (`cotovelo_joint`) liga `braco_link` $\rightarrow$ `antebraco_link` (na ponta do primeiro elo!) e também gira no eixo Y.
  4. Dica de ouro: onde fica o `<origin>` do visual do braço para que ele gire pela **ponta (ombro)** e não pelo meio da peça?

### 🛠️ Missão 4 (Programando TF em Python): Rastreador de Posição 3D
* **Onde editar:** [`src/meu_robo_description/meu_robo_description/controlador_juntas.py`](./src/meu_robo_description/meu_robo_description/controlador_juntas.py)
* **Seu objetivo:**
  1. Atualize a lista `msg.name` e `msg.position` do seu nó Python com os nomes das novas juntas que você criou nas Missões 1, 2 ou 3.
  2. Use `self.tf_buffer.lookup_transform(...)` para calcular a distância direta entre a roda traseira direita e a câmera (ou a ponta do braço robótico)!
