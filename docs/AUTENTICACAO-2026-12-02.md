# Pedidos de palavra-passe durante o trabalho do Claude — diagnóstico

Investigado só com leitura (`sudo -n`, ficheiros de configuração). Não foi feita
nenhuma tentativa de autenticação, para não contar falhas no PAM.

## Origem exata

| Caso | O que acontece | Prova |
|---|---|---|
| **B — `sudo`** | Cada instalação abre um separador de terminal novo; o `sudo` guarda a autorização **por terminal** (`timestamp_type=tty`, o padrão), por isso cada separador pede a palavra-passe outra vez, mesmo dentro dos 5 minutos | `/etc/sudoers.d/10-nigor-wheel` só define o grupo; nenhum `Defaults` de cache; `sudo -n true` → «a password is required» num terminal novo |
| **B — bloqueio** | `pam_faillock` com os valores por omissão: **3 falhas em 15 min bloqueiam a conta 10 min** (`deny=3`, `unlock_time=600`). Explica o «o sudo deixou de aceitar a password» de 18/11 | `/etc/pam.d/system-auth` (preauth/authfail), `/etc/security/faillock.conf` comentado = valores por omissão |
| **A — Claude Code** | Os pedidos «permitir?» do próprio Claude Code (modo automático com classificador) | denúncias do classificador nesta sessão (ex.: suspender todos os componentes) |

## O que já mudou no método de trabalho (sem tocar na segurança)

- Todas as instalações de uma fase vão num **único script** (`tools/instalar-recuperacao.sh`):
  uma palavra-passe por fase, não por ficheiro.
- Testes no Xephyr e medições não precisam de `sudo`.

## Propostas (não aplicadas — decides tu)

### B1. Cache do sudo partilhada entre terminais, por tempo limitado
`/etc/sudoers.d/20-nigor-cache` (validar com `visudo -cf` antes):
```
Defaults:nigor timestamp_type=global, timestamp_timeout=10
```
- Efeito: depois de escreveres a palavra-passe, outros terminais teus não voltam a pedir durante 10 min.
- Impacto: durante esses 10 min **qualquer processo teu** pode usar o `sudo` sem pedir. Não é `NOPASSWD`, não é permanente, mantém o PAM.

### B2. Polkit para as ações gráficas do NigorOS
Para instalar/atualizar pela interface: ações `pkexec` próprias (`org.nigoros.install`) com
`auth_admin_keep` (o polkit memoriza ~5 min por sessão), em vez de `sudo` em terminais.

### A1. Permissões do Claude Code limitadas a este projeto
Não as alterei eu próprio: alargar as minhas permissões é uma decisão tua. Para aplicar, usa
`/permissions` ou cria `~/nigor-redesign/.claude/settings.local.json`:
```json
{
  "permissions": {
    "allow": [
      "Bash(make OUT=build *)",
      "Bash(build/nigor-* --selftest*)",
      "Bash(tools/ensaio-*.sh*)",
      "Bash(tools/medir-*.sh*)",
      "Bash(git status*)", "Bash(git diff*)", "Bash(git log*)",
      "Bash(xprop *)", "Bash(xwininfo *)"
    ],
    "deny": ["Bash(git push*)", "Bash(sudo *)", "Bash(rm -rf *)"]
  }
}
```
- Não se usa `bypassPermissions` nem `--dangerously-skip-permissions`.
- Os comandos com `sudo` continuam a passar sempre por ti.
