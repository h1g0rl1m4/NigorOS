# NigorOS — referência de desempenho antes da próxima versão do CyberSafe

Medido em 2026-11-16, máquina de desenvolvimento (15 GB RAM, NVMe, ecrã 1920×1080 + HDMI),
CyberSafe 0.2.4-2 com os 4 motores ativos e a proteção em tempo real ligada.
Repetir com: `tools/medir-desempenho.sh 30 --clamscan` (só lê, não muda nada).

## Memória e CPU em repouso (amostra de 30 s, ambiente ligado há ~2 h)

| Grupo | Processos | Memória (PSS) | CPU média |
|---|---:|---:|---:|
| Nigor · nigor-bar | 1 | 7,5 MB | 0,3 % |
| Nigor · nigor-wm | 1 | 2,9 MB | 0,1 % |
| Nigor · nigor-desktop | 1 | 2,6 MB | 0,1 % |
| Nigor · tray, display, hotkeys, wobbly, theme | 5 | 3,0 MB | 0,0 % |
| Nigor · nigor-notify (novo, medido à parte) | 1 | ~14 MB RSS | 0,0 % |
| Compositor (picom) | 1 | 4,9 MB | 3,6 % |
| Servidor X (Xorg) | 1 | 64,7 MB | 12,0 % |
| Agente polkit | 1 | 5,1 MB | 0,0 % |
| **Ambiente Nigor (sem CyberSafe)** | | **~94 MB** | **~16 %** |
| CyberSafe · janela (Electron, 7 processos) | 7 | 279 MB | 19,2 % |
| CyberSafe · serviço (+ vigilante) | 2 | 92 MB | 0,8 % |
| CyberSafe · API local | 1 | 39 MB | 0,0 % |
| **CyberSafe (tudo)** | | **~410 MB** | **~20 %** |

Só com o serviço (unidade `cybersafe-linux.service`, app fechada): ~280 MB RSS, CPU ≈ 1 %.

**Com e sem CyberSafe** (app fechada durante 20 s): o Xorg continuou nos 12 % e o picom nos
~4 %, por isso **o CPU do Xorg não vem do CyberSafe**. O custo do CyberSafe é o da tabela:
~410 MB e ~20 % de um núcleo, quase tudo da janela Electron aberta em segundo plano.

## Custo de uma análise ClamAV (como o tempo real a faz hoje)

`clamscan` de um ficheiro pequeno: **7,9 s e 977 MB de pico de memória**, por ficheiro.

## Arranque

```
Startup finished in 5.852s (firmware) + 3.319s (loader) + 901ms (kernel) + 5.355s (initrd) + 32.177s (userspace) = 47.605s
graphical.target reached after 2.187s in userspace.
31.604s systemd-time-wait-sync.service
```

- O login de texto está disponível 2,2 s depois do espaço de utilizador; os 32 s vêm do
  `systemd-time-wait-sync` (espera pela hora da rede), que **não atrasa** o ambiente gráfico.
- Sessão Nigor: login às 11:09:03, componentes todos lançados às 11:09:13 (4 s de
  `nigor-session-start`, o resto é o `startx`/intro).
- O CyberSafe não está no arranque (nem autostart nem unidade ativa); hoje foi aberto à mão.

## Estabilidade

- 0 falhas (coredumps) desde o arranque; `nigor-wm`, `nigor-bar`, `nigor-desktop` e
  `nigor-hotkeys` a correr sem reinícios há ~2 h.
- CyberSafe: sem falhas; a instância extra do serviço (unidade com a app aberta) sai limpa
  («Outra instância já ativa no pipe»), sem roubar o socket.

## Para comparar na próxima versão

1. CPU da janela Electron em segundo plano (meta: perto de 0 % com a janela escondida).
2. Tempo e memória por ficheiro no tempo real (com o `clamd`, o esperado são milissegundos).
3. Memória do serviço sozinho (~280 MB hoje).
4. Repetir a tabela com `tools/medir-desempenho.sh` e juntar aqui.

## Do lado Nigor (fora do CyberSafe)

- **Xorg a 12 % em repouso — investigado.** Contagem de danos X (zonas redesenhadas) por
  janela, durante 6 s: a janela do **CyberSafe redesenha-se inteira ~58 vezes/s** (1200×820,
  parada, em segundo plano) e a app Claude ~30 vezes/s enquanto escreve. Os componentes
  Nigor (barra, wobbly, ambiente de trabalho, WM) quase não pintam. Com o picom suspenso, o
  Xorg desce para 2 %: o custo vem do picom compor no CPU (`backend = "xrender"`) cada
  redesenho dessas aplicações.
  - Do lado CyberSafe: parar a animação com a janela escondida ou desfocada.
  - Do lado Nigor (por decidir): experimentar `backend = "glx"` no picom, que passa a
    composição para a GPU. Precisa de testes com jogos e com o wobbly antes de mudar.
