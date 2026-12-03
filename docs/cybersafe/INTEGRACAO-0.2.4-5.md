# Integração CyberSafe Nigor 0.2.4-5

A 3 de dezembro de 2026, a Preview 2 foi descarregada da release pública. A assinatura Ed25519 do manifesto foi validada com a chave da edição Nigor já instalada. O tamanho, o SHA-256 e os metadados Arch do pacote corresponderam ao manifesto. A versão `0.2.4-5` foi instalada e o serviço de utilizador voltou ao estado ativo. [Preview 2](https://github.com/MatrixChill/cybersafe-assistant/releases/tag/nigor-v0.2.4-preview.2) · [Entrega técnica](https://github.com/MatrixChill/cybersafe-assistant/blob/80ebdcf07fbd7bc6973373cea6af81d7e62b75a4/docs/nigor-handoff/LINUX-NEXT-20261203.md) · [CI](https://github.com/MatrixChill/cybersafe-assistant/actions/runs/47096484349)

## Alterações no NigorOS

- O Centro de Segurança distingue as novas causas de degradação do ClamAV e mostra a versão e data de publicação da base quando o serviço as disponibiliza. Campos ausentes numa versão anterior continuam desconhecidos.
- O `nigor-exe` pede consentimento e envia uma cópia privada do EXE/MSI ao cliente oficial de inspeção. Só arranca o Wine com código zero, contrato v1, veredicto `no-indicator` e tamanho e SHA-256 iguais aos da cópia. O ficheiro original fica intacto. A inspeção dura no máximo 110 segundos antes do pedido de terminação e só aceita ficheiros regulares até 64 MiB.
- O bloqueio cobre a abertura pelo `nigor-exe`. A inspeção abrange o ficheiro selecionado. DLL, CAB e outras dependências externas, atalhos que invocam diretamente o Wine e execuções lançadas a partir de uma aplicação já aberta ficam fora dessa cobertura. Os instaladores com ficheiros auxiliares na mesma pasta podem precisar de adaptação porque o EXE/MSI inspecionado é iniciado a partir do prefixo.
- O serviço CyberSafe e as suas unidades systemd gerem o agendamento, a espera pelo GameMode e a atualização assinada. Estas capacidades são entregues pelo pacote, sujeito a instalação e consentimento para ativar os timers.

## Instalação e reversão

1. Obter da Preview 2 o pacote `cybersafe-assistant-nigor-0.2.4-5-x86_64.pkg.tar.zst`, o manifesto e a assinatura. O SHA-256 é `f3e7d8df42eb8d8f014e8800de1ea30d9732e964282e48fc76973e4bdc45decc`. Conferir a assinatura do manifesto com a chave de distribuição já instalada e validar o hash do pacote.
2. Com a interface CyberSafe fechada e os componentes compilados, executar `./tools/atualizar-cybersafe-preview2.sh DIRETÓRIO_DOS_RECURSOS` na sessão do utilizador. A partir de 0.2.4-2, o script verifica os dois pacotes, guarda uma cópia fria do perfil, atualiza pelo `pacman`, instala os três componentes e repõe o serviço.
3. Na instalação realizada, o backup do perfil ficou em `~/cybersafe-backup-pre-preview2.qVlTmOYM`, com acesso reservado a root. Os binários e o launcher anteriores ficaram em `/nigor/bin/*.pre-cybersafe-0245`. O pacote 0.2.4-2 verificado continua disponível para reversão. A orientação de reversão do serviço e do perfil está na entrega técnica.
4. Se o utilizador optar por análises periódicas, ativar o timer rápido diário ou o completo semanal e confirmar a análise concluída no histórico. Os dois timers estão instalados e desativados. A validação da instalação gráfica pelo feed e pelo polkit depende da promoção da pré-release para o canal dedicado.

## Estado da validação

No Xephyr, o launcher instalado passou um EXE benigno e um MSI produzido para o ensaio pelo CyberSafe real e pelo Wine real. O Notepad abriu e o MSI chegou ao fim da sequência de instalação. O registo do `msiexec` confirmou a cópia privada como origem. Em respostas controladas, o launcher também travou em caso de ameaça, suspeita, inconclusivo, falha operacional, JSON inválido ou hash divergente. Um ensaio de substituição do original confirmou que o Wine recebeu a cópia verificada.

Passaram 25 conjuntos de autotestes do NigorOS e 34 testes dirigidos do fornecedor para GameMode, estado e atualização. A instalação dos três componentes foi conferida byte a byte. O `pacman -Qkk` assinalou diferenças de permissões em oito diretórios partilhados de `/usr`. O serviço reportou monitorização pós-gravação e ClamAV degradado por assinaturas desatualizadas, base 28185 publicada a 16 de novembro. A instalação pelo atualizador gráfico continua por testar.

Com perfil descartável, `/tmp` isolado e um fornecedor de GameMode em D-Bus de teste, o pedido agendado aguardou enquanto havia um cliente ativo, foi admitido após o contador chegar a zero e terminou com seis ficheiros analisados, zero falhas, zero inconclusivos e zero ameaças. Na sessão habitual, a consulta ao canal assinado encontrou a Preview 1 e devolveu `downgrade-refused` com a Preview 2 instalada.

Foi encontrada a causa da degradação no modo gerido. A cópia privada antiga precedia a base do sistema. Depois de preservar e afastar a cópia, o motor passou para ativo e indicou a base 28199. O estado das definições e o calendário de atualização continuaram desatualizados. [Reprodução para o fornecedor](BUG-BASE-GERIDA-0.2.4-5.md)
