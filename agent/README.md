# TOKN Desktop Agent

Linux, Python 3.10+ без пакетов из pip. Служба работает от пользователя. На каждом компьютере нужны отдельный ключ сопряжения и свой `source`. Для объединения показаний одного аккаунта на двух ПК используйте одинаковый псевдоним.

## Установка

Из корня репозитория выполните под своей учётной записью

```sh
install -d -m 700 ~/.config/tokn ~/.local/share/tokn ~/.local/state/tokn
install -d ~/.config/systemd/user
cp -R agent ~/.local/share/tokn/
install -m 644 agent/systemd/tokn.service ~/.config/systemd/user/
```

Создайте `~/.config/tokn/config.json`. Минимальный вариант — `{"source":"desktop"}` для ПК или `{"source":"laptop"}` для ноутбука. Он передаёт пустые массивы до включения интеграций. Пример со всеми источниками

```json
{
  "source": "desktop",
  "host": "tokn.local",
  "port": 80,
  "codex_dir": "~/.codex/sessions",
  "codex_account": "main",
  "opencode_port": 4096,
  "polza": true,
  "polza_account": "main"
}
```

Удалите параметры ненужных источников. Указывайте только каталог журналов одного аккаунта Codex или один файл. При первом запуске агент читает все JSONL в указанном дереве, затем проверяет изменения раз в пять секунд и дочитывает добавленные строки. В памяти остаются позиции чтения и показатели. Записи больше 1 МиБ пропускаются.

В `~/.config/tokn/pairing.key` нужен выданный при сопряжении ключ из 32 **сырых байтов** без перевода строки. Реализация USB-сопряжения зависит от T06. Для Polza.ai дополнительно нужен файл `~/.config/tokn/polza.key` с текстом ключа без префикса Bearer. Оба файла должны принадлежать пользователю, иметь права 0600 и быть обычными файлами. Не записывайте секреты в unit, аргументы процесса и репозиторий.

```sh
systemctl --user daemon-reload
systemctl --user enable --now tokn.service
systemctl --user status tokn.service
```

После изменения настроек или ключа выполните `systemctl --user restart tokn.service`. Для остановки и отмены автозапуска — `systemctl --user disable --now tokn.service`.

В доверенной LAN проверьте `getent hosts tokn.local`. Нужна поддержка mDNS системным резолвером. Имя разрешается заново при подключениях. Поиск произвольных экземпляров DNS-SD по SRV не реализован. При отключённом multicast укажите адрес с дисплея в `host`. HTTP с HMAC защищает целостность, содержимое пакета видно в сети. Не удаляйте файл счётчика `~/.local/state/tokn/<source>.json` при перезапуске. Агент обновляет снимок при изменениях и каждые 10 секунд, при ошибках увеличивает паузу до 60 секунд.

## Показатели

- Codex использует только события `event_msg/token_count` с `rate_limits`. Длительность берётся из `window_minutes`. Время события сохраняется даже после 300 секунд, истёкшие окна исключаются. Это локальные измерения квот Codex по подписке ChatGPT. Прямой запрос [account/rateLimits/read](https://developers.openai.com/codex/app-server/) и активность сессий Codex в T02 не входят. Для сравнения изучены [usage.py](https://github.com/austingregoryus/VibeMonitor/blob/71ed0e9/bridge/vibemonitor/usage.py) и [collector_codex.py](https://github.com/austingregoryus/VibeMonitor/blob/71ed0e9/bridge/vibemonitor/collector_codex.py). Код написан самостоятельно.
- OpenCode слушает [события](https://opencode.ai/docs/openapi.json) только на 127.0.0.1 через /api/event или /global/event. Поддержан локальный сервер без Basic Auth. История не загружается. После обрыва нужны новые события. До получения суммарного расхода сессии токены равны null. Qwen обозначает семейство модели, поставщик подписки и квота не определяются.
- Polza.ai запрашивает [доступный баланс](https://polza.ai/docs/api-reference/other/balance-v2.md) не чаще раза в минуту и [расходы ключа](https://polza.ai/docs/api-reference/other/key) раз в пять минут. После 401 требуется перезапуск с действующим ключом. При 429 учитывается Retry-After. На дисплей уходит только available в копейках. Локально сохраняется последняя сводка в `~/.local/state/tokn/polza.json`. Она остаётся после отключения интеграции. Для просмотра выполните

```sh
cd ~/.local/share/tokn
python3 -m agent --stats
```

Поле `observed_at` относится к балансу. `organization_spent_kopecks` — траты организации за всё время, если доступны. В `key_usage_kopecks` хранятся траты ключа за день, неделю, месяц и всё время. Эти категории могут пересекаться.

## Проверка без личных данных

Из корня репозитория выполните

```sh
python3 -B -m unittest discover -s agent/tests -v
python3 -B -m unittest discover -s tests -v
```

Тесты используют временные файлы, локальные HTTP-заглушки и синтетические события. Для A2 и P3 на стенде перезапустите службу, смените адрес устройства, отключите сеть каждого источника на 31 секунду и восстановите её. Проверьте сохранение seq, обнаружение, состояния offline и возврат свежих данных. Для A3 и A4 отдельно сверьте события установленной версии OpenCode и реальный ответ Polza.ai только после согласования владельца.
