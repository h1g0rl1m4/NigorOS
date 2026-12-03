# Roteiro

Estados: **CONCLUÍDO** · **NECESSITA DE VALIDAÇÃO** (feito, falta o ensaio certo) ·
**EM DESENVOLVIMENTO** · **PENDENTE** · **BLOQUEADO**. Nenhum item está CONCLUÍDO só por
existir código: o ensaio está na coluna «Validado em». Sem datas prometidas.
Atualizado a 3/12/2026; o estado pormenorizado está em [docs/PROJECT-STATUS.md](docs/PROJECT-STATUS.md).

## Prioridade (ordem da missão atual)

| Prio. | Item | Estado | Validado em | Falta |
|---|---|---|---|---|
| P0 | Documentação e GitHub a refletir o estado real | NECESSITA DE VALIDAÇÃO | Guias do repositório | confirmar sincronização |
| P0 | Vidro dinâmico | EM DESENVOLVIMENTO | Menu no Xephyr com XRender | alargar a outros componentes e validar a sessão física |
| P1 | Dois estilos da barra | NECESSITA DE VALIDAÇÃO | Xephyr, alternância em tempo real e persistência | instalação e teste físico |
| P1 | Som: estabilidade (reprodução longa, dispositivos) | NECESSITA DE VALIDAÇÃO | reconstrução igual ao binário; Xephyr (demo) | ensaio prolongado na sessão real |
| P1 | Rede e Wi-Fi | NECESSITA DE VALIDAÇÃO | Xephyr (painel) | ligar/desligar/esquecer com hardware real |
| P1 | Definições reorganizadas; barra de título própria | PENDENTE | — | categorias pedidas; cada opção com efeito real |
| P1 | Centro de Aplicações | NECESSITA DE VALIDAÇÃO | autotestes (argumentos); Xephyr (pesquisa) | instalar/remover a sério numa VM |
| P1 | Identidade Red Velvet | EM DESENVOLVIMENTO | paleta e aplicações nativas no Xephyr | rever restantes símbolos, painéis e arranque |
| P2 | Papel de parede que segue a cor de destaque | PENDENTE | — | proposta técnica antes de implementar |
| P2 | Pesquisa no conteúdo dos ficheiros | PENDENTE | — | manter leve |
| P2 | Activity Bar: progresso e volume | PENDENTE | — | — |
| P2 | Ficheiros: vista dividida, pré-visualização | PENDENTE | — | — |
| P2 | ISO nova | BLOQUEADO | — | perfil archiso em falta neste computador |
| P2 | Instalador | NECESSITA DE VALIDAÇÃO | — | VM com discos descartáveis |
| P3 | Atualizações automáticas (repositório assinado) | PENDENTE | — | arquitetura primeiro |
| P3 | Jogos (Steam, Proton, Lutris) | PENDENTE | — | documentar o que for testado |

## Feito

| Item | Estado | Validado em |
|---|---|---|
| Barra, menu Iniciar, Activity Bar (capa local e http, anterior/seguinte) | CONCLUÍDO | autotestes; Xephyr; sessão real |
| Index em tempo real (inotify, exclusões) | CONCLUÍDO | autotestes; teste real na pasta pessoal |
| Liquid Glass em lente (toda a interface) | CONCLUÍDO (Xephyr) / NECESSITA DE VALIDAÇÃO (bandeja, Super+V e barras de título: no próximo login) | autotestes; Xephyr; sessão real (barra, notificações) |
| Spotlight (gota e luz da barra), fiel ao original | CONCLUÍDO | autotestes; Xephyr |
| Ficheiros: menu de contexto, F2, extrair/comprimir, Ctrl+Z, arrastar, progresso | CONCLUÍDO | autotestes; Xephyr com rato |
| Aplicações Windows sem o disco Z: | CONCLUÍDO (EXE) / NECESSITA DE VALIDAÇÃO (MSI) | Bloco de Notas do Wine |
| Captura de ecrã (zona inclinada/transparente corrigida) | CONCLUÍDO | autotestes; Xephyr; sessão real |
| Arranque gráfico (Plymouth) | NECESSITA DE VALIDAÇÃO | edições verificadas em cópias; falta arrancar |
| Ecrã de bloqueio | NECESSITA DE VALIDAÇÃO | autotestes; falta PAM com palavra-passe real |
| Calculadora | BLOQUEADO | código-fonte perdido; só o binário |
