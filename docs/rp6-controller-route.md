# RP6 — gravar a rota da igreja à cidade

Use um APK e um módulo compilados do mesmo commit. Mantenha o jogo e o save que já estão no aparelho. O gravador fixa um estado completo do controle físico por quadro, incluindo combinações, valores analógicos, duração e soltura.

## Um teste físico

1. Conecte o RP6 por USB. No PowerShell, cole:

   ~~~powershell
   python C:\HulkPocket\tools\rp6.py run --install --module C:\HulkPocket\build\pc-module\HulkPocket-module.zip --direct --record-pad --frames 9000 --timeout 420 --screenshot-every 10 --max-screenshots 28
   ~~~

2. Jogue normalmente. Entre em **Continue Game**, volte ao jogo na igreja, passe pelo portal verde e jogue por cerca de 30 segundos na cidade. Use **Voltar do Android** uma vez e espere o PowerShell terminar.

3. Abra a pasta do teste:

   ~~~powershell
   explorer (Get-ChildItem C:\HulkPocket\build\rp6-runs -Directory | Sort-Object Name -Descending | Select-Object -First 1).FullName
   ~~~

Guarde `pad-input.hpad` junto de `pad-input.json`. Para revisão, use `summary.json` e as capturas. A lista `checkpoints` relaciona cada captura ao quadro mais recente no relatório. Esse número é aproximado porque a captura e a atualização do relatório ocorrem separadamente. Os arquivos ficam na pasta local `build`.

## Replay e benchmark

Para medir uma vista urbana com o Hulk parado, derive uma cópia da gravação com `rp6.py pad-hold ORIGEM.hpad SAIDA.hpad --from-frame N --frames TOTAL`. Os quadros anteriores a `N` permanecem iguais aos da gravação. A partir de `N`, o controle fica conectado, com botões e analógicos em repouso. A cópia conserva a identificação do APK, do módulo e do save. Confira as capturas e escolha um intervalo estável depois de o jogo carregar a cidade. Use os mesmos limites de carga para aprovar ou rejeitar o benchmark.

- Use `run --direct --replay-pad CAMINHO --frames N`, com `N` igual ao campo `frames` de `pad-input.json`. O replay normal verifica o APK instalado, o módulo esperado, as opções de vídeo e a impressão digital dos saves da gravação. O jogo pode gravar normalmente durante a rota. Se o hash inicial mudar, escolha manualmente um estado apropriado antes de gravar outra rota.
- Para comparar versões, use `rp6_bench.py --replay-pad CAMINHO --gameplay INÍCIO FIM` com os pares APK/módulo de A e, opcionalmente, B. Um par precisa corresponder à gravação. Escolha o trecho depois da captura que mostra a entrada na cidade e antes de qualquer pausa, em múltiplos de 60. Confira as imagens também no primeiro replay normal. Um perfil semelhante de draws ajuda a rejeitar rotas diferentes. As capturas confirmam a cena.
- As métricas `heavy_*` usam somente janelas completas desse trecho com mais de 450 draws médios por quadro. As métricas `session_*` e os contadores acumulados incluem a sessão toda, inclusive menus.
- `--script` e `--script-file` continuam aceitando os pulsos de 12 quadros. `--dim` escurece somente a janela do jogo. O brilho normal volta ao encerrar ou sair dela.
- No resumo, `frame_limit` indica o limite de quadros, `android_back` indica Voltar, `activity_destroyed` indica que a tela foi destruída, `timed_out` indica tempo limite do PC e `guest_watchdog` indica tempo limite nativo. `android_stop_unknown` é a classificação de relatórios antigos sem origem detalhada. `process_disappeared` indica que o processo sumiu sem confirmação de crash.
