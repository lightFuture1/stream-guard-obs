# Stream Guard for OBS

Локальный аудиофильтр для микрофона и звука компьютера в OBS Studio 33+ x64 на Windows. Для каждого источника можно выбрать русский, английский или оба языка. Фильтр задерживает звук на 3–5 секунд и заглушает фрагменты с распознанными словами из словаря. Для проверки есть тестовый режим со словами «банан» и `banana`.

**Статус версии 0.3.0.** Доверенно подписанного выпуска пока нет. На тестовом компьютере Windows остановила загрузку DLL с кодом 4551. Прежде чем использовать фильтр в эфире, нужна проверка на локальной записи с обоими источниками. Распознавание речи может пропускать слова.

[Настройки фильтра и синхронизация видео](PLUGIN-README.md) · [Происхождение словарей](presets/SOURCES.md)

## Как собрать на Windows

Нужны OBS Studio 33 x64, Python 3.12 x64, Visual Studio 2022 с инструментами C++ x64 и Windows SDK. Из корня репозитория в PowerShell:

```powershell
py -3.12 -m venv .venv
.\.venv\Scripts\python -m pip install vosk==0.3.45 numpy==2.2.6 scipy==1.15.3
.\.venv\Scripts\python native\bootstrap.py
.\.venv\Scripts\python download_models.py
.\.venv\Scripts\python native\fetch_nsis.py
.\native\build.ps1 -BuildTests
.\.venv\Scripts\python native\package.py
.\native\check-release.ps1
.\.venv\Scripts\python tests\test_native_distribution.py
.\native\tools\nsis-3.13\makensis.exe /V3 /INPUTCHARSET UTF8 native\installer.nsi
```

Для portable OBS передай `-ObsDirectory` в команду сборки. Готовая папка плагина будет в `native/stage-0.3.0/stream-guard`, тестовые архив и установщик — в `dist`.

Для сквозной проверки аудио на машине с голосами Microsoft David Desktop и Microsoft Irina Desktop запусти `tests\make_speech.ps1` в Windows PowerShell, затем `.\.venv\Scripts\python native\smoke_obs.py --audio --obs "путь к OBS"`. Тест подаёт синтетическую речь в два источника OBS. Микрофон для него не требуется.

## Code signing policy

Проект пока не имеет сертификата издателя или одобрения SignPath Foundation. Выпуск для использования с включённым Smart App Control требует проверки доверия каждого исполняемого компонента и проверки обработки звука. В сборке четыре сторонних DLL из поставки Vosk. Подпись файла плагина не подтверждает происхождение этих библиотек. [Условия SignPath Foundation](https://signpath.org/terms)

## Данные и лицензия

Плагин обрабатывает речь локально. При сборке скачиваются заголовки, модели и инструменты. Исходный код плагина распространяется под GPL-2.0-or-later. Для выбранных записей словаря действуют условия CC BY 4.0. [Лицензия кода](LICENSE) · [Атрибуция словаря](presets/SOURCES.md)
