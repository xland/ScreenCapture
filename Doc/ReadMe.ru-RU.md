[简体中文](https://github.com/xland/ScreenCapture/) | [English](./ReadMe.en-US.md) | Русский | [Bahasa Indonesia](./ReadMe.id-ID.md)

![banner](./banner.png)

**ScreenCapture** Мощный и компактный инструмент для создания скриншотов в Windows.

## Возможности

- Скриншоты, аннотирование, скроллинг-скриншоты (длинные снимки), запись экрана (GIF/MP4), распознавание текста (OCR), распознавание QR-кодов.
- Пипетка с горячими клавишами для копирования цветов RGB (`Ctrl+R`), HEX (`Ctrl+H`) и CMYK (`Ctrl+K`).
- Рисование эллипсов, идеальных кругов (удерживайте `Shift`), прямоугольников, квадратов (удерживайте `Shift`), стрелок, нумерованных меток и т.д.
- Рисование кривых, прямых линий (удерживайте `Shift`), мозаики, ластика, текста.
- Изменение или удаление нарисованных элементов в любое время (наведите мышь на элемент).
- Отмена (`Ctrl+Z`), повтор (`Ctrl+Y`), сохранение в файл (`Ctrl+S`), сохранение в буфер обмена (`Ctrl+C` или двойной щелчок).
- Высокая скорость работы при низком потреблении памяти.
- Компактный размер, один исполняемый файл, установка не требуется, не требует сторонних DLL (кроме распознавания текста).
- Поддерживает различные аргументы командной строки для прямого запуска указанной функции.
- Поддерживает режим однократного запуска (процесс не остаётся работать в памяти после завершения).
- Поддержка нескольких языков.

## Загрузка

[Release](https://github.com/xland/ScreenCapture/releases/) (1MB)

## Поддерживаемые операционные системы

- Windows 10 1607 или новее

## Компиляция

- Ветка main зависит от GUI-фреймворка [Ling](https://github.com/xland/Ling).
- Проект может быть скомпилирован с помощью Visual Studio 2026 (с установленным набором инструментов для разработки на C++).
- [2.4.25 (на основе D2D)](https://github.com/xland/ScreenCapture/tree/2.4.25) или [2.3.3 (на основе Qt)](https://github.com/xland/ScreenCapture/tree/2.3.3_qt) — предыдущие стабильные ветки.

## Командная строка

```
// Завершить процесс сразу после завершения съёмки.
> ScreenCapture.exe --auto-quit=true

// После выделения области не показывать панель инструментов, а сразу перейти к указанной функции:
// long — длинный снимок
> ScreenCapture.exe --enter=long
// video — запись экрана
> ScreenCapture.exe --enter=video
// ocr — распознавание текста
> ScreenCapture.exe --enter=ocr
// qr — распознавание QR-кода
> ScreenCapture.exe --enter=qr

// Аргументы можно комбинировать, например: без значка в трее, процесс выходит сразу после длинного снимка.
> ScreenCapture.exe --enter=long --auto-quit=true
```

## Плагин распознавания текста (OCR)

Скачайте последнюю версию инструмента распознавания текста [ImageReader.exe](https://github.com/xland/ImageReader/releases) (около 25 МБ) и поместите этот файл в тот же каталог, где находится ScreenCapture.exe, либо в каталог `%appdata%\ScreenCapture\plugin`, затем перезапустите приложение.

## Поддержать проект

<table>
  <tr>
    <td align="center">
      <img alt="Alipay" src="./alipay.jpg" width="160" height="160">
      <p>Alipay</p>
    </td>
    <td align="center">
      <img alt="WeChat" src="./wechat.png" width="160" height="160">
      <p>WeChat</p>
    </td>
    <td align="center">
      <img alt="WeChat автора" src="./author.jpg" width="160" height="160">
      <p>WeChat автора</p>
    </td>
    <td align="center">
      <img alt="QR-код официального аккаунта" src="./gongzhonghao.jpg" width="160" height="160">
      <p>Блог WeChat: Desktop Software</p>
    </td>
  </tr>
</table>
