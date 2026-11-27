# PC Simulator – Python mod (stage 1)

Мета: у грі PC Simulator (com.Yiming.PC 1.8.3, arm64) мати Python, який запускається всередині віртуального ПК.

## Що в репо
- `input/base.apk`, `input/arm64.apk` – з твого XAPK (32-біт не використовується).
- `tools/metadata_strings.txt` – усі імена з global-metadata.dat.
- `.github/workflows/analyze.yml` – Stage 1: дампить класи/методи гри.

## Що робити
1. Створи репозиторій на GitHub, залий туди цю папку (разом з `input/`).
2. Actions -> "Stage 1" -> Run workflow.
3. Скачай артефакт `pcsim-dump` і скинь мені `dump.cs`, `script.json` (і `dumper.log`, якщо помилка).
Після цього я пишу Stage 2: патч + збірка підписаного APK.
