# Segurança

## Comunicar uma vulnerabilidade

Não abras uma *issue* pública para falhas de segurança. Usa o separador
**Security → Report a vulnerability** deste repositório (aviso privado do GitHub).
Diz o componente, a versão ou o commit, os passos para reproduzir e o impacto.

## Âmbito

- Componentes do NigorOS neste repositório (barra, menu, WM, ecrã de bloqueio,
  definições, captura, integração do CyberSafe).
- O **motor** do CyberSafe é de outro projeto
  ([MatrixChill/cybersafe-assistant](https://github.com/MatrixChill/cybersafe-assistant));
  problemas no motor comunicam-se lá.

## Notas

- O ecrã de bloqueio autentica por PAM (serviço `nigor-lock`). Como em qualquer
  bloqueio X11, se o processo for terminado à força a sessão fica desbloqueada.
- A ISO live usa a conta `root` sem palavra-passe (comportamento normal de uma
  imagem live do Arch). Não uses a sessão live como sistema permanente.
