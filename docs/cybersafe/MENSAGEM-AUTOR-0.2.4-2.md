Olá! Testámos o CyberSafe Linux 0.2.4-2 no NigorOS e a integração está feita do nosso lado.

**O que correu bem**
- Pacote da release `linux-v0.2.4-arch-preview.2` verificado (SHA-256 confere) e instalado com o pacman, sem conflitos.
- `test_adapter`: 0 falhas. A referência compila sem avisos.
- Serviço de utilizador: arranca e responde em ≈1,7 s. ClamAV e YARA aparecem como «Não instalado» (antes: YARA em «Erro crítico») — correção confirmada.
- Análise benigna (4 ficheiros) pelo cliente e pela nossa interface: aceite com `scanId`, concluída em ≈0,5 s, 4 inconclusivos (sem ClamAV/YARA), 0 falhas, 0 ameaças.
- Canal de atualizações: `up-to-date`, assinatura `ed25519-verified`.

**O que integrámos no Nigor**
- O vosso adaptador `cybersafe/nigor.hpp`, sem alterações, no painel da barra (`AsyncPoller`, `latest()`, `refreshNow()`, `engineText()`, `scanText()`, `openApp()`) e num ponto de estado no botão da barra (60 s, em segundo plano).
- O Security Center de referência, adaptado ao tema do Nigor (`nigorTheme()` → tokens de `appearance.h`), com as seis secções, escolha de ficheiro/pasta, descarregar e instalar atualizações (o comando oficial num terminal, porque o Nigor ainda não tem agente polkit gráfico), e o `NotificationSink` ligado ao nosso aviso curto.
- Entradas no menu e nas Definições.

**O que encontrámos (passos no relatório)**
1. O cliente sai com `1` («indisponível») em pedidos recusados e sem credencial; o CONTRATO diz `2`. Ex.: `cybersafe-nigor-status scan relativo`, `… scan --consent /nao/existe`, `… cancel --consent 'x;rm'`, `XDG_CONFIG_HOME=/tmp/vazio cybersafe-nigor-status`.
2. O exemplo de `INTEGRACAO.md` pode mostrar «Protegido» com a monitorização desligada (`toText(Safe)`).
3. `cybersafe-linux-update --help` (comando desconhecido) faz a consulta de rede e sai `0`.
4. `download` não dá progresso no CLI.
5. `install --consent` precisa de agente polkit; sem ele, só num terminal. Um `reason: "no-polkit-agent"` ajudaria.
6. Na referência: corridas de dados entre os trabalhadores e o desenho, janela a piscar, fechar com o zenity aberto bloqueia, `WM_CLASS` igual ao da app Electron. Já corrigido do nosso lado; fica a nota para a referência.
7. Com o serviço parado, o cliente demora ≈5,5 s a dizer «indisponível» (5 tentativas).

**Ainda por testar**
Instalação real de uma versão nova (não havia versão superior no canal; testámos o percurso com dados simulados), monitorização ligada, e tudo isto numa sessão Nigor depois de reiniciar.

Obrigado pelo trabalho de preparação!
