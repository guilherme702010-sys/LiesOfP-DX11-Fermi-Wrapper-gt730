# LiesOfP-DX11-Fermi-Wrapper-gt730

# Lies of P - DX11.1-to-DX11.0 Wrapper (Fermi / Legacy GPUs)

Uma `d3d11.dll` customizada escrita em C++ e desenvolvida especificamente para fazer o **Lies of P** (Unreal Engine 4) rodar em placas de vídeo antigas limitadas ao **DirectX 11 (`Feature Level 11_0`)** e **sem suporte a Vulkan** (como a arquitetura NVIDIA Fermi).

---

## 🎯 O Problema
O *Lies of P* exige DirectX 12 ou `D3D_FEATURE_LEVEL_11_1` por padrão para abrir. Em placas antigas como a **GT 730 (GF108 Fermi)**, **GTX 550 Ti** ou **GTX 560**:
* Soluções como **DXVK** não funcionam porque essas GPUs não possuem suporte a Vulkan.
* Emuladores via CPU (como o `dxcpl` / WARP) jogam todo o processamento para o processador, tornando o jogo injogável (1 a 3 FPS).

## 💡 A Solução
Este *wrapper* intercepta e adapta as chamadas específicas da `d3d11.dll` exigidas pelo *Lies of P*, contornando a checagem de *Feature Level 11_1* e repassando a renderização diretamente para o hardware nativo (`11_0`), mantendo o desempenho real da placa de vídeo.

---

## 🎮 Compatibilidade Testada
* **Jogo:** Lies of P (PC)
* **Placa testada:** NVIDIA GeForce GT 730 (Chip GF108 Fermi, DDR3, Driver 391.25)
* **Resultado:** ✅ Abre e roda em *gameplay* com excelente estabilidade e desempenho.

*(Nota: Esta versão foi feita sob medida para o **Lies of P**. Pode funcionar em outros jogos baseados na Unreal Engine 4 com a mesma trava de DX11_1, mas não é garantido.)*

---

## 🚀 Como Usar (Para Jogadores)

1. **Baixe a DLL:** Vá até a aba **[Releases](../../releases)** aqui no GitHub e baixe o arquivo `d3d11.dll`.
2. **Cole na pasta do executável:** Copie a `d3d11.dll` para a pasta onde fica o executável real do jogo:
   `Lies of P\LiesofP\Binaries\Win64\` (junto ao arquivo `LOP-Win64-Shipping.exe`).
3. **Force o modo DirectX 11 (Obrigatório):**
   * **Via Atalho (Windows):** Crie um atalho do `LOP-Win64-Shipping.exe` (ou use o atalho do jogo), clique com o botão direito nele > **Propriedades** > no campo **Destino**, dê um espaço no final após as aspas e adicione `-dx11` (Exemplo: `"C:\...\LOP-Win64-Shipping.exe" -dx11`). Clique em **Aplicar** e abra o jogo por esse atalho.
   * **Via Steam:** Clique com o botão direito no jogo > **Propriedades** > em **Opções de Inicialização**, digite `-dx11`.
4. **Para remover:** Basta apagar a `d3d11.dll` da pasta `Win64` e remover o `-dx11`.

---

## 🛠️ Como Compilar (Para Desenvolvedores)
1. Crie um projeto **Dynamic-Link Library (DLL)** em C++ no **Visual Studio**.
2. Substitua o código pelo arquivo `.cpp` deste repositório.
3. Configure a arquitetura de saída para **x64** e compile em modo **Release**.

---

## 🌎 English Summary
A custom C++ `d3d11.dll` wrapper tailored specifically to run **Lies of P** on legacy GPUs limited to **Direct3D 11 (`Feature Level 11_0`) without Vulkan support** (such as NVIDIA Fermi GF108/GF116). Place `d3d11.dll` inside `LiesofP\Binaries\Win64\` and launch the game with the `-dx11` argument. Tested and running smoothly on a GT 730 Fermi.

---

## ⚠️ Aviso
Projeto experimental voltado para preservação de hardware antigo e testes técnicos. Use por sua conta e risco.
