# Auditoria do HulkPocket — 29/11/2026

Estado do port nativo ARM64 de *The Incredible Hulk: Ultimate Destruction* (Xbox) para o Retroid Pocket 6 (Adreno 740), branch `experiment-vulkan-runtime`, revisão `84ba46b`. Tudo o que está aqui foi medido em relatórios do RP6 ou em testes do PC; o que não foi observado no aparelho está marcado como tal.

---

## 1. Resumo

| Item | Situação |
|---|---|
| Executa no RP6 | Sim. Carrega, menus, vídeos e gameplay com Vulkan. |
| Sessão mais longa | 10.800 frames (o limite de 6 min do preview), **zero falhas gráficas coletadas** (`50a22bf`, modo coleta). |
| Efeitos de tela | Cadeia de bloom/cor completa todo frame (cópia de tela, alvos 320×240 e 160×120, pixel shaders do jogo). |
| Desempenho | 30 fps nas cenas leves; **média 20,6 fps** e ~16 fps nas pesadas (~300 draws/frame) em `d70d99d`. Meta: 30 fps estáveis. |
| Saves | Escrita implementada (`d70d99d`), mas **o app fechou ao salvar**. Causa ainda desconhecida; o próximo relatório traz o tombstone do Android. |
| Validação | Local-first: `dev.ps1 validate` (testes + workflows no WSL + APK). GitHub como checagem final. |
| Segurança | Hook de pre-commit contra dados do jogo, chave de assinatura fixa fora do repositório, sandbox de arquivos com `O_NOFOLLOW`. |

**Avaliação geral:** a base técnica está sólida e o jogo já é jogável por minutos sem lacunas gráficas conhecidas. Os dois bloqueios para "jogável de verdade" são **(1) o crash ao salvar** e **(2) desempenho nas cenas pesadas**. Depois vêm os limites do modo diagnóstico e a experiência de uso.

---

## 2. O que foi feito (marcos)

### 2.1 Renderização (Vulkan)
- Iluminação fixa e de dupla face (inclusive com vertex programs), modo de transformação priv, viewport scale.
- `CopyRects` ao vivo (endereço Thunderclap `0x0037F3B0`), alvos auxiliares sem profundidade, pacote `SetRenderTarget` (NOP, WAIT_FOR_IDLE, FLIP_STALL, CONTROL0, AA control).
- Shaders de passagem (`X_VERTEXSHADER_FLAG_PASSTHROUGH`), primeiro pixel shader ao vivo completado pela definição do jogo (`X_D3DPIXELSHADERDEF`), modos de textura vindos de `D3DRS_PSTEXTUREMODES`, texturas antigas em estágios desligados.
- Sampler `CLAMP_OGL` (aproximação declarada, igual ao xemu), eye vector, atributos de vértice constantes sintetizados (v10/v11).
- Cada aceitação é estrita: valores que mudariam o resultado continuam parando com o valor no relatório.

### 2.2 Sistema e kernel
- Sandbox gravável para saves em `UDATA\56550039` (dois níveis, nomes FATX, disposições NT completas, apagar ao fechar, truncar).
- Limites e watchdogs do preview preservados.

### 2.3 Processo e ferramentas
- **Chave de assinatura fixa**: APKs instalam por cima, saves e jogo importado sobrevivem.
- **Validação local-first** (`tools/local_validate.py`, `dev.ps1 validate`): seleciona os workflows que um push acionaria e roda os passos reais no WSL; APK no Windows com a mesma chave do CI.
- **Censo NV2A** (`tools/census_nv2a_methods.py`): lista os comandos de GPU que o código recompilado pode enviar; reduziu dezenas de idas e voltas a uma.
- **Modo coleta** ("Coletar erros"): uma sessão lista todas as lacunas gráficas em vez de parar na primeira.
- **Relatório mais rico**: superfícies nas mensagens de erro, série completa de desempenho, contadores de tempo de desenho, histórico de saída do processo com tombstone.
- **Script de módulo** `~/gerar-modulo.sh`: um comando confere revisão, gera o módulo e verifica o zip.

### 2.4 Linha do progresso no RP6
| Revisão | Até onde chegou |
|---|---|
| `c62b5eb` | frame 553 (iluminação em vertex program) |
| `f22580f` | primeira cópia de tela → alvo do bloom |
| `0445ffc` | **8.591 frames** de gameplay com efeitos |
| `50a22bf` | **10.800 frames, zero falhas** (modo coleta) |
| `d70d99d` | ~4.480 frames; fechou ao salvar |

---

## 3. Arquitetura — avaliação

**Como funciona:** o código do Xbox é recompilado para ARM64 (XboxXBERecomp). O D3D original do XDK continua rodando; o HulkPocket intercepta draws, setters e algumas funções, e **decodifica os comandos NV2A** que o XDK escreve no push buffer, traduzindo para Vulkan.

**Pontos fortes**
- Fidelidade: o que chega ao renderizador é o que o hardware receberia.
- Falhas nunca ficam escondidas: cada recurso novo é nomeado.
- Testes de pixel reais no PC (lavapipe) cobrindo cada correção.

**Pontos fracos**
- Cada recurso de GPU novo vira uma parada (mitigado pelo censo e pelo modo coleta).
- O XDK grava alguns registradores no próprio caminho de draw, que é substituído; foi preciso buscar valores em definições e tabelas do jogo (feito com checagem cruzada).
- Arquivos grandes: `xbe_kernel_session.h` (2.668 linhas), `xbe_d3d8_bridge.h` (1.326), `test_offscreen.cpp` (1.888). Funciona, mas dificulta revisão.
- Modelo de submissão **síncrono** ao GPU (cada envio espera o término).

**Alternativa estrutural (decisão sua, ainda aberta):** adotar a camada D3D HLE do XboxXBERecomp (MIT, mesma interface de backend). Eliminaria a classe de paradas "comando NV2A desconhecido", mas é uma mudança de vários dias com risco de regressão. Com o modo coleta mostrando zero lacunas, **não recomendo agora**.

---

## 4. Desempenho — diagnóstico e plano

### 4.1 Medições (`d70d99d`, 75 janelas, ~4.500 frames)
| Métrica (por frame) | Valor |
|---|---|
| fps médio / cenas pesadas | 20,6 / ~16 |
| Tempo de desenho (CPU no caminho de draw) | 27,7 ms (32,2 nas pesadas) |
| Tempo do jogo (inclui setters) | 15,8 ms |
| Envios ao GPU | ~8 (eram ~16 com lote de 16) |
| Espera nos envios | 5,6 ms |
| Comparação de texturas | 1,2 ms |
| Leituras de volta (readbacks) | 1,0 ms, ~1,85 por frame |
| Linhas de log | ~460 por frame (77% `D3D LIGHT OBSERVE`) |

Cerca de 18 ms/frame do desenho não eram explicados por trabalho de GPU. Causa identificada e corrigida em `685086f`: o `gpu::State` (46,8 KB) era copiado inteiro várias vezes por draw e duas vezes por setter. **Efeito ainda não medido no RP6.**

### 4.2 Plano de otimização (ordem por evidência e custo)
| # | Otimização | Evidência | Custo | Risco |
|---|---|---|---|---|
| 1 | Cortar log quente no modo compacto (`LIGHT OBSERVE`, `DSOUND CALL`, etc.: só primeira ocorrência/mudança) | 460 linhas/frame | Baixo | Baixo |
| 2 | Medir o efeito das cópias removidas; tirar a última cópia por draw (`Snapshot` e a cópia de replay) | 46,8 KB × draws | Baixo | Baixo |
| 3 | **Submissão assíncrona**: 2–3 command buffers com fences, sem esperar a cada lote; esperar só em consumidores reais (readback, present) | 5,6 ms + serialização CPU/GPU | Médio | Médio |
| 4 | Cópias e alvos auxiliares no GPU (image copy em vez de readback → memória do jogo → upload) | 1,85 readbacks/frame + cópias pela CPU | Médio | Médio |
| 5 | Verificação de textura sem `memcmp` completo por draw (contador de versão via hooks de Lock/Unlock, ou rastreio de escrita por página) | 1,2 ms | Médio | Médio |
| 6 | Consultas de oclusão sem espera (resultado com um frame de atraso, como o hardware) | `query_flushes` (0 nesta sessão; monitorar) | Baixo | Baixo |
| 7 | Cache persistente de pipelines/SPIR-V entre execuções | travadas na primeira vez que um efeito aparece | Baixo | Baixo |
| 8 | Variante de build "perfil": `-O3`, LTO nos nativos, mantendo símbolos | build debug atual | Baixo | Baixo |
| 9 | Depois de 1–8: medir o tempo puro do código recompilado do jogo | guest 15,8 ms (hoje inclui hooks) | — | — |

Regra: **uma otimização por vez, sempre com a série de PERF do relatório antes e depois**. Nada de otimização especulativa.

---

## 5. Riscos e dívidas técnicas (priorizados)

| Prioridade | Item | Estado |
|---|---|---|
| **Alta** | App fecha ao salvar | Causa desconhecida; tombstone no próximo relatório |
| **Alta** | Saves nunca confirmados no aparelho | Testes no PC passam; falta salvar → fechar → carregar no RP6 |
| **Alta** | Desempenho nas cenas pesadas | Plano da seção 4 |
| Média | Limites do preview (10.800 frames, watchdog 600 s, 8.192 draws/frame) | Encerram sessões longas por design; retirar quando estável |
| Média | `D3DDevice_Reset` envia comandos de inicialização ainda não aceitos (censo) | Pode parar ao mudar opções de vídeo |
| Média | Relatório gravado a cada 2 s (perde o fim em crashes) | Mitigado pelo histórico de saída do Android |
| Baixa | `CLAMP_OGL` aproximado (anel externo de texels com filtro linear) | Declarado no relatório, igual ao xemu |
| Baixa | v3/v4/v7/v8 constantes não sintetizados (comportamento antigo mantido) | Reportado uma vez quando lido |
| Baixa | Dupla face com vertex program sem oB0: cores da frente | Escolha igual à Thunderclap; não verificado no NV2A |
| Baixa | `SetGammaRamp` não integrado | Sem chamadas observadas em gameplay |
| Baixa | Underruns de áudio (~1.400–1.900 frames/sessão, ~30–40 ms) | Pouco audível; investigar depois |
| Processo | Arquivos muito grandes no núcleo | Dividir em módulos quando a frente de compatibilidade estabilizar |
| Processo | Filtros `paths:` dos workflows | Lacuna do Vulkan corrigida em `84ba46b`; revisar os demais |

---

## 6. Ferramentas

### 6.1 Já em uso
| Ferramenta | Para quê |
|---|---|
| `dev.ps1 validate` | Testes, workflows selecionados no WSL, APK assinado e registrado |
| `run_ci_local.py` | Passos reais do GitHub Actions no WSL |
| `census_nv2a_methods.py` | Lista de comandos NV2A do jogo (rodar no Termux) |
| Modo coleta | Todas as lacunas de uma sessão |
| `gerar-modulo.sh` | Módulo da revisão certa em um comando |
| Relatório do preview | Eventos, PERF por janela, coleta, histórico de saída |
| Testes `test_offscreen` (lavapipe) e `test_xbe_kernel_session` | Pixels reais e kernel no PC |
| Referências (facts only) | Thunderclap, nxdk, xemu, Cxbx-Reloaded, XboxXBERecomp |

### 6.2 Recomendadas
| Ferramenta | Valor | Requisito |
|---|---|---|
| **Contador de fps na tela** (opção do launcher) | Você vê o efeito de cada versão sem esperar minha análise | Só código |
| **Contadores por fase no PERF** (push, setters, sync, replay, gravação de comandos) | Fecha o "tempo sem explicação" de vez | Só código |
| **Exportação automática** do relatório ao fechar/travar | Menos passos por teste | Só código |
| **Captura de frame local** (gravar o fluxo de draws de um frame e reproduzir no PC com lavapipe/RenderDoc) | Depurar imagem errada sem o aparelho | Grande; dados do jogo ficam só local, nunca no repositório |
| Perfetto / simpleperf / Android GPU Inspector | Perfil exato de CPU/GPU no RP6 | **ADB** (decisão sua; hoje não usamos) |
| Testes automáticos no RP6 (`dev.ps1 cycle`) | Ciclos de minutos sem você | **ADB** |

---

## 7. Como continuar — plano recomendado

### Fase 1 — Estabilidade (agora)
1. Teste da `84ba46b`: salvar; se fechar, exportar o relatório (traz o tombstone).
2. Corrigir a causa do crash; confirmar **salvar → fechar app → carregar**.
3. Cortar o log quente (item 1 da seção 4) — ganho garantido e sem risco.
**Saída:** save confirmado no RP6 e sessão de 6 min sem crash.

### Fase 2 — Desempenho
4. Medir as cópias removidas (série de PERF).
5. Submissão assíncrona (item 3), depois cópias no GPU (item 4), depois texturas (item 5).
6. Contador de fps na tela para você acompanhar.
**Saída:** ≥ 28 fps nas cenas pesadas, medido em janelas de PERF.

### Fase 3 — Jogável de verdade
7. Retirar/ampliar os limites do preview (frames, watchdog, draws) de forma configurável.
8. Sessão de 1 hora com save/load e temperatura sob controle.
9. Cache persistente de pipelines (sem travadas na primeira vez).
**Saída:** 1 hora contínua com saves.

### Fase 4 — Produto
10. Widescreen (o jogo tem modos 16:9 nativos), mapeamento de controles, interface simples.
11. Resolução interna maior, se sobrar desempenho; opção experimental de 60 fps.
12. Dividir os arquivos grandes do núcleo; revisar filtros de CI.
13. Merge na `main` **somente com sua autorização**, com o GitHub Actions verde.

---

## 8. Processo recomendado (cadência)

- **Por correção:** commit → `dev.ps1 validate` local → push (CI remoto em segundo plano, sem esperar) → APK local enviado.
- **Por teste no RP6:** um APK + um módulo da mesma revisão; jogue, exporte, envie o relatório e uma frase sobre o que aconteceu.
- **Exploração:** modo coleta (muitas lacunas por sessão). **Confirmação:** modo normal (estrito).
- **Desempenho:** sempre comparar a série de PERF entre duas versões, uma mudança de cada vez.
- **GitHub Actions:** conferir antes de chamar uma versão de final e antes de qualquer merge.

---

## 9. Decisões que dependem de você

| Decisão | Opções | Minha recomendação |
|---|---|---|
| ADB / depuração por Wi‑Fi | manter sem ADB / habilitar | Habilitar acelera muito o ciclo e permite perfis exatos; manter sem também funciona, só mais devagar |
| Camada D3D HLE | manter decodificação NV2A / migrar | Manter agora (zero lacunas na última sessão) |
| Ordem Fase 1 x Fase 2 | estabilidade primeiro / desempenho primeiro | Estabilidade primeiro (o crash ao salvar bloqueia progresso real) |
| Merge na `main` | quando | Depois da Fase 3 |

---

## Atualização — teste da `84ba46b`

O app passou a fechar antes do menu: três saídas com `status=139` (SIGSEGV capturado pelo handler de falha, que encerra antes de o relatório gravar a linha). As otimizações nativas de cópia da `685086f` foram **revertidas** para você voltar a jogar. Elas voltam uma por vez, cada uma com teste do caminho ao vivo (setters e draws, hoje sem cobertura no PC). O handler de falha agora grava a falha num arquivo próprio e chama o tratador de crash do Android (tombstone com backtrace). A exportação anexa os dois. Novo risco registrado: `XbeKernelSession::Call` ocupa 339,5 KB de pilha por chamada e é reentrado pelo `DrawVerticesUP`.

## Atualização — causa do crash ao salvar (e30b7b4)

Não era save corrompido: o `XCalculateSignatureBegin` do XAPI lia a exportação de dados do kernel `XboxSignatureKey` (ordinal 325), que não estava ligada e por isso caía numa página de guarda sem memória (`0x0F000000 + 325 × 4 KB = 0x0F145000`). A chave agora é derivada do certificado do XBE do próprio usuário (mesma fórmula do Xbox, com uma chave local pública no lugar do segredo da Microsoft). Saves funcionam e são verificados no HulkPocket, mas não servem num Xbox real. Risco resolvido: **saves**. Item novo de auditoria: revisar a lista de exportações de dados ainda em página de guarda (a nota de falha nomeia a ordinal se alguma for lida).

## Atualização — segundo save, áudio e excesso de log (acaf843)

- **Save:**
  - O primeiro save funciona. Na segunda tentativa, o jogo nunca chegou a gravar.
  - Causa provável: o kernel informava os arquivos do save com o atributo de disco (somente leitura).
  - Corrigido: no partition1, arquivos agora aparecem como NORMAL e pastas como DIRECTORY. Há teste do fluxo de regravação.
  - Se ainda falhar, o relatório passa a mostrar as consultas de atributo e as escritas por handle.
- **Áudio:**
  - O som não parou por falta de dados (underrun de só 0,25 s). O mixer gerou silêncio por cerca de 70 s.
  - Agora, a cada 10 s, uma linha `HULK AUDIO WINDOW` registra o estado das vozes e streams, para achar a causa sem chute.
- **Desempenho/relatório:**
  - Foram 1,5 milhão de linhas de log por sessão, cada uma uma chamada de sistema na thread do jogo.
  - No modo compacto, as linhas repetitivas passam a ser amostradas; erros continuam sempre registrados.
  - É um ganho pequeno e seguro. Os ganhos grandes seguem no plano: cópias por draw, submissão assíncrona e verificação de texturas.
- **Memória:** PSS de cerca de 1,37 GB, e o Android mata o app em segundo plano. A investigar: buffers do lote Vulkan, cores auxiliares e cópias de textura.
- **Collect:** apareceu uma lacuna nova, "Fixed texture argument lacks resource" (frame 1615, 116 draws).

## Atualização — testes da 2cdfbb6

- **Parada do jogo (modo normal):**
  - O estágio de textura 1 lia uma textura não definida, e o jogo parava no frame 5729.
  - O XDK trata isso passando a cor atual adiante, e a mesma regra já existe no código de shader vendorizado. Corrigido, com teste de pixel.
- **Save:**
  - O primeiro save grava; a sobrescrita abre os arquivos e fecha sem escrever.
  - O motivo ficou escondido pela deduplicação de logs da versão anterior.
  - Agora toda operação no save sai com o handle, numa seção própria do relatório.
- **Áudio:**
  - Depois de uma cutscene, 14 vozes tocam mas o mix sai zerado.
  - A janela de áudio agora mostra o pico em cada estágio do mixer, para achar onde o som zera.
- **Módulo:** passa a ser gerado no PC (74 s), sem Termux.

## Atualização — causa do "Damaged save game" (b8a3123)

- **O save gravado é válido:** o tamanho no cabeçalho e a assinatura conferem, e a chave e a criptografia do kernel estão corretas.
- **A causa:**
  - O kernel convertia "fim da listagem" (STATUS_NO_MORE_FILES) no erro 317 em vez de 18.
  - Com isso, o jogo via o fim da lista de saves como erro do disco. O resultado eram as linhas "Damaged save game" e o save que nunca sobrescrevia.
- **Correção:** todos os status que o sistema de arquivos devolve agora têm o erro Win32 correto, com teste. Status sem tradução passam a aparecer no relatório.

## Atualização — sobrescrever save (29dfd83, vídeo)

- **No vídeo:** apertar A sobre um save existente voltava direto para o menu de pausa.
- **Causa:** para sobrescrever, o jogo primeiro apaga o save antigo. O Xbox apaga cada arquivo abrindo-o "dentro" da pasta já aberta, e o nosso kernel negava esse tipo de abertura.
- **Correção:** essas aberturas agora são aceitas, restritas à mesma pasta e com as mesmas regras de nome. Há teste da sequência de exclusão do Xbox, e falhas de abertura no save passam a aparecer no relatório.

## Atualização — save funcionando (e72ceb9)

- Salvar, sobrescrever e carregar funcionam no RP6, confirmado pelo usuário e pelo relatório.
- Nesta sessão o áudio ficou contínuo por 240 s, inclusive depois dos saves.
