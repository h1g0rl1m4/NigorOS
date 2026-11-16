# Diagnóstico — motores do CyberSafe (ClamAV + YARA) não instalavam

Data: 2026-11-16 · Sistema: NigorOS (Arch, pacman 7.1, GnuPG 2.4.9, archlinux-keyring 20260909)

## Resumo

Os motores não instalavam por **três causas encadeadas**. A principal era o porta-chaves do
pacman viver em memória (herança da ISO live). As outras duas impediam o CyberSafe de
resolver isso sozinho e de ficar saudável depois.

| # | Causa | Efeito | Estado |
|---|-------|--------|--------|
| 1 | Unidade `etc-pacman.d-gnupg.mount` da ISO live ficou no sistema instalado e montava um **tmpfs** em `/etc/pacman.d/gnupg` em cada arranque | O porta-chaves ficava vazio/incompleto a cada boot; o pacman parava em `checking keys in keyring` ou dava `keyring is not writable` / `public keyring not found` | Corrigido (`tools/corrigir-keyring.sh`, commit `119d2a4`) |
| 2 | Faltava o agente polkit gráfico (`polkit-gnome`); o `nigor-session-start` já o arranca, mas o pacote nunca foi instalado | O botão «Instalar» do CyberSafe usa `pkexec pacman -S …`; sem agente, o pkexec falha sem mostrar janela de senha | Corrigido (`tools/instalar-motores.sh`) |
| 3 | Mesmo instalado, o ClamAV não traz bases de assinaturas; sem `freshclam` o motor fica «sem base» e o CyberSafe reporta-o como degradado | Motor ClamAV presente mas inútil | Corrigido: `freshclam` + `clamav-freshclam-once.timer` (atualização diária) |

## Provas

**Causa 1 — tmpfs no porta-chaves**

```
Nov 16 11:08:51 systemd[1]: Mounting Temporary /etc/pacman.d/gnupg directory...
Nov 16 11:08:51 systemd[1]: Mounted Temporary /etc/pacman.d/gnupg directory.
Nov 16 11:37:50 systemd[1]: etc-pacman.d-gnupg.mount: Deactivated successfully.   ← correção aplicada
```

A tentativa de instalação (11:12) ocorreu com o tmpfs montado e parou em
`(3/3) checking keys in keyring`. Os comandos sugeridos (`pacman-key --init` /
`--populate archlinux`) funcionavam **só até ao reinício seguinte**: recriavam as chaves dentro
do tmpfs, que desaparecia no boot. Por isso o problema «voltava sempre».

Depois da correção (as mesmas três assinaturas, verificadas com o porta-chaves em disco):

```
clamav-1.5.4-2    GOODSIG Pierre Schmitz      TRUST_FULLY
yara-4.5.8-2      GOODSIG Felix Yan           TRUST_FULLY
libmilter-8.18.2  GOODSIG George Rawlinson    TRUST_FULLY
```

`/etc/pacman.d/gnupg` está agora em `/dev/nvme0n1p2 ext4` (disco), 183 chaves.
A unidade antiga está guardada em `/nigor/arquivo-morto/systemd/etc-pacman.d-gnupg.mount`.

**Causa 2 — sem agente polkit**

```
$ cybersafe-linux-diagnose
  clamav: missing → remedy: ["pkexec","pacman","-S","--needed","clamav"]
$ ls /usr/lib/polkit-gnome          → não existe
$ pgrep -af polkit                  → só polkitd (sem agente de sessão)
```

O `nigor-session-start` (linhas 47–54) tenta arrancar
`/usr/lib/polkit-gnome/polkit-gnome-authentication-agent-1` só se existir; como não existia,
saltava em silêncio. O Centro de Segurança da Nigor contornava isto abrindo um `xterm`
(agente de texto do pkexec), mas a app CyberSafe não.

**Causa 3 — bases ClamAV**

O pacote `clamav` instala `freshclam.conf` pronto (espelho `database.clamav.net`), mas
`/var/lib/clamav` fica vazio até correr `freshclam`. O pacote também não ativa nenhuma
unidade de atualização.

## Correção aplicada

`tools/instalar-motores.sh` (commit `825143a`), corrido com sudo:

1. Recusa correr se o porta-chaves ainda estiver em memória.
2. `systemctl daemon-reload` — esquece a unidade tmpfs que ainda aparecia carregada (inativa).
3. `pacman -S --needed clamav yara polkit-gnome`.
4. `freshclam` — primeira descarga das bases (~300 MB).
5. `systemctl enable --now clamav-freshclam-once.timer` — atualização diária curta, sem o
   daemon `freshclam -d` sempre em memória (coerente com a otimização de RAM já feita).

Reverter: `sudo systemctl disable --now clamav-freshclam-once.timer && sudo pacman -Rns clamav yara polkit-gnome`.

## O que fica de fora (de propósito)

- `clamav-daemon` (clamd) não é ativado: consome ~1 GB de RAM com as bases carregadas;
  o CyberSafe usa `clamscan` sob pedido.
- Regras YARA: o diagnóstico diz «corpus do pacote não encontrado neste caminho; o serviço
  reporta o estado real». As regras vêm com o CyberSafe e só o serviço as confirma.

## Causa 4 (descoberta na verificação) — o serviço só deteta motores ao arrancar

A app CyberSafe arranca no login e traz o serviço embutido (`@cybersafe/service`). Depois de
instalar, continuava a dizer `clamav: unavailable (not-installed)`, porque os motores só são
detetados no arranque. Reabrir a app resolve. Fica para reportar ao autor: devia voltar a
detetar sozinho (ou no «Atualizar»).

## Verificação (2026-11-16 12:00)

```
clamscan: ClamAV 1.5.4/28185          yara: 4.5.8
bases: main.cvd (3 287 027 assinaturas), daily.cvd, bytecode.cvd em /var/lib/clamav
timer: clamav-freshclam-once.timer ativo (próxima execução em ~12 h)
polkit: polkit-gnome-authentication-agent-1 a correr
teste EICAR: clamscan → Eicar-Signature FOUND

cybersafe-linux-diagnose: clamav ok · clamav-database ok · yara ok
cybersafe-nigor-status (depois de reabrir a app):
  engines: clamav active · yara active · hashDb active · native active
```

O aviso `Clamd was NOT notified` do freshclam é esperado: o clamd não está ativo (ver acima).

## O que ainda não está bem

`protection: {"status":"critical","enabled":false}`: a **proteção em tempo real está desligada**
nas definições do CyberSafe. Não tem a ver com os motores: é uma opção da app, que ficou
como estava. Enquanto estiver desligada, o ícone na barra mostra o estado crítico.
