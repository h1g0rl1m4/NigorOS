# Mixer Flow — apresentação sobre AUDIO-006

Implementação nativa C++17/X11. **Não instalada. Executar testes exclusivamente em sandbox.** O modo normal é live e usa o cliente AUDIO-006 existente; `--demo` é explícito e não cria cliente/conexão de áudio. O protótipo anterior e o mixer instalado permanecem preservados nas entregas anteriores.

## Organização

- `frontend.cpp`: vista Flow, eventos X11, foco, paginação de saídas e loop combinado.
- `mixer_view.h`: estado visual, limites, layout e SliderDrag originais (sem reimplementação).
- `demo_data.h`: dados sintéticos, usados somente por `--demo`.
- `audio_presenter.h`: máquina de estados testável, intenções, serialização, preview e confirmação.
- `audio_port.h`: ligação fina aos métodos públicos de `nigor_audio::Client`.
- `../ui/audio_client.h`: cópia byte-idêntica à versão AUDIO-006 aprovada, SHA-256 `85a3e7da9142582b77e34efe15afa4b143d6bfcecf9cebc440da05dd8d774362`. Não foi alterado o backend original da worktree partilhada.

Não há outro servidor/backend, shell por gesto, thread, serviço novo ou alteração a PipeWire/WirePlumber/ALSA. Xft, Xlib, Xext, libpulse são bibliotecas já existentes; Xtst/Xvfb/bubblewrap são usados nos testes. As primitivas de desenho ember/fluent continuam reutilizadas sem alterações.

## Estado e identidade

Uma operação distingue intenção, valor enviado, último resultado de releitura e fase (Queued/Sent/Confirmed/Failed/Unconfirmed). O snapshot observado é a fonte dos valores reais; a vista usa preview da intenção durante o gesto e enquanto há escrita pendente. Uma confirmação antiga não elimina uma intenção mais recente nem ressuscita uma intenção cancelada.

Há no máximo uma escrita global em curso. Cada alvo/tipo mantém a intenção mais recente. Volume é enviado no máximo uma vez por50ms e apenas quando a API está pronta e livre; a posição final permanece em fila. Busy não é uma rejeição da intenção. Retorno true do cliente significa enviado, não confirmado. A releitura deve coincidir em valor (arredondamento de1%), mute ou nome da saída. Uma primeira releitura ainda antiga mantém a operação a confirmar até atualização ou timeout, sem novo envio. Confirmação significa estado observado, não autoria exclusiva face a outros clientes.

Falha/timeout não provocam repetição automática. A API já impõe timeout3s/reconexão5s; a apresentação inclui guarda adicional3,5s para um port sem progresso. Uma escrita incerta permanece indicada como tal; nova intenção explícita é necessária. A perda de ligação invalida as filas e os IDs da época anterior.

Master resolve a saída no início do gesto. Mudança de default, remoção ou substituição por outra saída com mesmo nome mas índice diferente cancelam o gesto/intenções afetadas. IDs visuais dos streams incluem época/geração; histórico de alvos removidos é eliminado. Uma reutilização de índice de stream indistinguível entre snapshots não é comprovável com a API atual; não se promete uma identidade imutável que ela não fornece.

Uma linha representa um **fluxo**, não um grupo presumido de aplicações. Nome disponível e ícone genérico de áudio; não se inventam marcas ou PIDs. A escolha da saída chama apenas selectOutput(name); não chama nenhuma operação de mover streams. A política externa do servidor pode reagir à mudança de default por conta própria.

A disponibilidade é lógica (serviço pronto e saída enumerada). A API não expõe disponibilidade física de portas/cabo. Volumes externos acima100% são limitados visualmente, com indicação, sem serem normalizados automaticamente por uma escrita.

## Interação e desenho

Os sliders originais usam ButtonPress/GrabSuccess, MotionNotify e ButtonRelease; continuam locais/fluídos enquanto a escrita é assíncrona. A captura é libertada ao terminar ou cancelar. Um FocusOut antigo da transição PointerRoot→janela só cancela se XGetInputFocus confirmar que a janela já não tem o foco. Isso evita perder o primeiro arrasto, preservando o teste de perda real de foco.

Mute não altera o volume. Setas/Home/End, M/Space, Tab/Shift+Tab e scroll/PgUp/PgDn continuam disponíveis. As saídas são paginadas em grupos de3, com setas e roda, incluindo em320×540. A lista de fluxos também tem scroll. Os botões de cenários/+/- só existem no modo demo.

O loop processa X11, tick/reconciliação e redraw dirty, depois espera pelo descritor X11/libpulse usando a API existente. Não bloqueia em XNextEvent quando o áudio tem de acordar a vista. Há timeout até500ms para manutenção/reconexão, reduzido durante operações; não há timer de16ms permanente. Transições visuais imediatas, sem blur/transparência/animações contínuas.

## Testes reproduzíveis

A receita integrada compila em /tmp e usa o mesmo executável para modo live e regressão demo:

```bash
/home/<utilizador>/nigor-mixer-frontend/tests/run_mixer_live.sh /tmp/mixer-live-release-evidence
SANITIZE=1 /home/<utilizador>/nigor-mixer-frontend/tests/run_mixer_live.sh /tmp/mixer-live-asan-evidence
```

Usar diretórios novos. A receita monta o filesystem real read-only, cria /tmp/run privados, isola PID/rede/IPC e limpa o ambiente. Xvfb :86 e PipeWire/WirePlumber/pipewire-pulse são privados; apenas saídas nulas e streams de /dev/zero. Os sinais do fixture atingem exclusivamente processos criados nesse namespace. Não existe acesso ao X/áudio da sessão principal.

Inclui modelo original, máquina de estados com fake test-only, matriz real com9 saídas, pausa/timeout/reconexão do servidor privado, remoção durante gesto, volume/mute individual, valores externos e amostras de estabilidade/CPU/RSS. Escrita rejeitada é injetada deterministicamente no fake; isso não equivale a testar uma política real de permissões do servidor. O teste não declara reprodução audível.

`--inspect` publica estado visível/sintético e contador de envios numa propriedade X11 para testes; não é transporte IPC de áudio. Na execução normal a propriedade não é publicada.

## Próxima fase

Antes de instalar: revisão independente, conferir entrega/hash/bibliotecas, preparar candidato único de mixer, metadados/backups/rollback e autorização nominal. Não reutilizar D-040/D-041 como autorização de substituir esta nova versão. Não é necessário instalar barra, helper ou configuração com esta integração. Testes reais audíveis e hardware HDMI/USB/Bluetooth dependem de instalação/ativação e autorização separadas. Não fechar TASK-0020/U8 ou a validação real AUDIO-006 por resultados privados.
