# CyberSafe 0.2.4-5 — seleção da base ClamAV no modo gerido

## Reprodução no NigorOS

1. Instalar a Preview 2 num perfil que ainda tenha uma base diária completa de uma versão anterior do CyberSafe. Neste ensaio, a base privada era a 28185, de 16 de novembro de 2026.
2. Deixar o FreshClam do sistema gerir uma base mais recente. O comando `clamscan --version` e a inspeção do cabeçalho com `sigtool --info /var/lib/clamav/daily.cld` confirmaram a base 28199, de 2 de dezembro de 2026.
3. Consultar `cybersafe-nigor-status`. O serviço reportava `management=managed`, mas selecionava a base 28185 e marcava o motor como degradado com `definitions-stale`.
4. Parar o serviço, mover a pasta de assinaturas privadas para uma cópia de segurança e voltar a arrancar. O motor passou para `active`, com a versão 28199 e sem motivo de degradação. A projeção `definitions.clamav` continuou com `state=desactualizado` e datas do ciclo de 16 de novembro.

## Alterações pedidas ao fornecedor

- Fazer a seleção e o diagnóstico respeitarem a gestão configurada. O modo gerido deve preferir a base do sistema depois de validar a sua leitura e carga. Se recorrer à base privada, deve declarar o recurso e a respetiva razão. O veredicto, o diagnóstico e a versão apresentada devem referir-se à mesma base.
- Reconciliar a projeção do estado das definições com a base ativa. Os campos de sucesso, tentativa e próxima verificação devem indicar a origem externa quando confirmada ou ficar desconhecidos. Um ciclo local antigo não deve aparecer como o próximo ciclo no modo gerido.
- Cobrir em teste a instalação anterior com base privada antiga, base de sistema recente, serviço gerido e reinício. Cobrir também base do sistema ilegível, ausência de assinaturas e reabertura após o FreshClam concluir uma atualização.

No NigorOS, a base privada original ficou preservada numa cópia de segurança. A prevenção global continua por confirmar. A verificação antes da execução aplica-se aos ficheiros abertos pelo `nigor-exe`.
