# CyberSafe como componente opcional do NigorOS

Decisão: **a ISO do NigorOS não traz o CyberSafe instalado nem ligado.** Enquanto a proteção
for experimental, o NigorOS não a apresenta como proteção obrigatória nem por omissão.
O código de integração (barra, painel, Centro de Segurança, notificações, firewall) vai sempre
na ISO e fica invisível até o pacote existir.

## O que a ISO leva

| Sempre | Porquê |
|---|---|
| `nigor-notify`, `notify-send` (`libnotify`) | notificações para todas as apps, não só o CyberSafe |
| `polkit` + `polkit-gnome` | pedidos de autorização gráficos (firewall, instaladores) |
| `nftables` + `nigor-firewall` | firewall disponível, **desligada** até o utilizador a ligar |
| `nigor-security`, `nigor-security-center` | só aparecem com o CyberSafe instalado |

| Não leva | Instala-se depois, por escolha |
|---|---|
| `cybersafe-assistant-linux-lite` | pacote do autor (release assinada no GitHub) |
| `clamav`, `yara` | motores; ~185 MB instalados + ~110 MB de bases |

## Comportamento sem o CyberSafe (verificado no código e nos self-tests)

- Barra: sem ícone (só aparece se `/usr/bin/cybersafe-nigor-status` existir).
- Menu Iniciar: «CyberSafe» e «Centro de Segurança» não aparecem; programas fixados que não
  estejam instalados deixam de aparecer em geral.
- Definições: sem a página «Segurança».
- Firewall e notificações funcionam na mesma.

## Instalar (utilizador, depois da instalação do NigorOS)

```bash
# 1. Pacote do CyberSafe (verificar o SHA-256 publicado pelo autor antes de instalar)
sudo pacman -U cybersafe-assistant-linux-lite-<versão>-x86_64.pkg.tar.zst
# 2. Motores e bases
sudo pacman -S --needed clamav yara
sudo freshclam
sudo systemctl enable --now clamav-freshclam-once.timer
# 3. Abrir a app uma vez (cria a credencial privada do serviço)
cybersafe-assistant-linux-lite
# 4. Opcional: proteção com a app fechada → Centro de Segurança › Definições ›
#    «Ligar ao iniciar sessão…» (o mesmo que systemctl --user enable --now cybersafe-linux.service)
```

No repositório de desenvolvimento, `tools/instalar-motores.sh` faz o passo 2 e verifica que o
porta-chaves do pacman está em disco.

## Remover

```bash
systemctl --user disable --now cybersafe-linux.service
sudo systemctl disable --now clamav-freshclam-once.timer
sudo pacman -Rns cybersafe-assistant-linux-lite clamav yara
# Perfil e quarentena do utilizador (o pacman não os apaga; ver a quarentena antes!):
#   ~/.config/cybersafe-assistant-linux-lite   ~/.cybersafe-linux-lite
```

Depois de remover, a barra, o menu e as Definições voltam a esconder o CyberSafe no
próximo arranque de cada componente.

## Para uma ISO futura com o CyberSafe estável

- Repositório pacman assinado do autor (`repo-add` + chave GPG importada por `pacman-key`),
  como o próprio CyberSafe recomenda em `LIMITACOES.md`; o instalador do NigorOS pode
  então oferecer uma caixa «Instalar CyberSafe» (desmarcada por omissão).
- Nunca ativar `cybersafe-linux.service` na imagem: a escolha é do utilizador no primeiro uso.
