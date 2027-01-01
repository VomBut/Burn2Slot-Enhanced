# M06-05a — карта активных входов ручного режима (v0.6.4 / 604)

Refs [#204](https://github.com/VomBut/Burn2Slot-Enhanced/issues/204).
Срез master: `3648f76ea84feeea58215f756a8c3f5f87c1749f`. Ссылки ниже
закреплены на этом срезе, чтобы номера строк не менялись при последующих PR.
Это аудит текущего поведения, не новая политика допуска и не инструкция
по проведению разрушительных тестов на реальном картридже. Все примеры
проверки относятся только к синтетическим данным и FakeBus/host shim.

## Сверка с v0.6.5 / 605

На [срезе a616245a](https://github.com/VomBut/Burn2Slot-Enhanced/tree/a616245a9990bab45263556ae2c68299e30f4223)
границы ручной отмены сохранились. Ссылки в основном тексте ведут на 604.

| Действие | Где действует B | Что учитывать перед запуском |
| --- | --- | --- |
| [Отдельные тесты NOR, SAVE и EEPROM](https://github.com/VomBut/Burn2Slot-Enhanced/blob/a616245a9990bab45263556ae2c68299e30f4223/arm9/source/main.cpp#L302-L327) | До подтверждения, для EEPROM также при выборе размера | Во время теста интерфейс не передаёт запрос остановки. Предыдущие данные могут быть потеряны. |
| [Auto SAVE](https://github.com/VomBut/Burn2Slot-Enhanced/blob/a616245a9990bab45263556ae2c68299e30f4223/arm9/source/save_test.cpp#L160-L169) | До подтверждения | [Запрос FLASH ID](https://github.com/VomBut/Burn2Slot-Enhanced/blob/a616245a9990bab45263556ae2c68299e30f4223/arm9/source/save_test.cpp#L91-L106) отправляет команды записи. На SRAM они могут изменить байты ещё до определения типа. |
| [Ручная запись игры](https://github.com/VomBut/Burn2Slot-Enhanced/blob/a616245a9990bab45263556ae2c68299e30f4223/arm9/source/main.cpp#L371-L417) | В меню и в точках опроса во время операции | [Перед пробой буфера и стиранием](https://github.com/VomBut/Burn2Slot-Enhanced/blob/a616245a9990bab45263556ae2c68299e30f4223/arm9/source/flasher.cpp#L445-L477) программа проверяет запрос остановки. При отмене возможна команда сброса NOR. Уже стёртые данные не восстанавливаются. |

Для #88 резервная копия нужна до первой потенциальной записи, включая
пробу ID на неизвестной памяти. В этой сборке QuickBackup проверяется
на HOST. Рассчитывать на автоматическую копию в меню DS пока нельзя.

## 1. Термины и общие ворота

- **Пассивный доступ**: только чтение ROM/SAVE (или файла); запуск
  `inspect(bus,false)` не отправляет команд картриджу [Inspect], [Menu].
- **Активная команда**: запись в интерфейс шины, в том числе запрос режима
  CFI/ID, сброс режима, выбор банка или запрос чтения EEPROM. Не всякая
  такая запись является программированием пользовательских данных.
- **Разрушительная команда**: стирание сектора/чипа, запись маркеров,
  шаблонов, ROM или SAVE. Ошибка, тайм-аут и отмена не возвращают прежние
  данные; счётчики успешных операций не гарантируют, что оборванная
  операция ничего не изменила.
- **Безопасная отмена** ниже означает отсутствие новых изменений данных
  текущей операцией; не восстановление уже уничтоженных предыдущим тестом
  данных. Для режима ID отдельно различаем «без новых команд» и
  «без намеренной записи пользовательских данных».

В [MenuModel] находятся пункты обоих меню. [Menu] направляет A к
соответствующей функции; B имеет приоритет. При `fault` доступны только
результаты и отчёт; при отказе часов недоступны активные операции
(вход в комплексную проверку сам по себе не разрешает X). Режим SD без
кэша DVM также блокирует активные тесты и запись [SdGate], [Suite].
Перед отдельными пунктами Identify/NOR/SAVE сбрасываются поля readback,
timing и session в RAM, ещё до подтверждения; это не запись на картридж.

[Confirm] проверяет B раньше A. [Controls] устанавливает запрос B только
при `writing=true` после `beginWrite()`. В standalone Identify, NOR,
SRAM/FLASH/Auto и EEPROM нет `beginWrite` и нет переданного `WriteStop`:
вывод прогресса не означает поддержку остановки. В ручной записи и
разрушительном Suite работает кооперативная остановка между завершёнными
операциями. Выключение питания не является безопасной отменой.

## 2. От кнопки до первой активной команды

### 2.1 Определить чип (JEDEC/CFI)

Диагностика → «Определить чип» → A → предупреждение о перезаписываемом
картридже → A → `scanNor → idScan → inspect(bus,true)` [Identify].
После чтения заголовка, зеркал и пассивного SAVE выполняются запросы CFI,
затем JEDEC через `writeRom`; после каждого запроса — reset и сравнение
снимка области ROM [Inspect]. Это **команды идентификации**, а не
намеренное стирание/программирование ROM или SAVE. Несовпадение снимка
прерывает поиск и устанавливает `fault` через `idScan`.
Неизвестный ID/неподходящий профиль не дают разрешения на NOR-тест.
Совпадение ограниченного снимка не доказывает сохранность всего объёма
на произвольной неподдерживаемой плате.

Последняя возможность отменить без команд — B в предупреждении. После
A UI не опрашивает B как запрос остановки; даже отказ может следовать
после запросов и сбросов режима. FakeBus: [CoreId], [GateTests] уже
различают пассивный доступ, активные команды ID, нулевые erase/program/
SAVE и ошибку reset. Для проверки сохранности сравнивать массивы целиком,
а не требовать нулевой `romWrites` у активного ID.

### 2.2 NOR: тест адресов / полный тест

Диагностика → соответствующий пункт → A → предупреждение → A →
`activeNor(false/true)` [NorUi]. Если `cart.commanded=false`,
первой активной командой будет запрос CFI в `idScan` (раздел 2.1).
Затем проверяется 32 МиБ и `testNor` повторно проверяет допуск:
известная геометрия, алгоритм, восстановление режима, допустимое окно
[Admission]. Только после этого первая разрушительная операция —
`Nor::erase` первого сектора в цикле маркеров [NorMarks].
Ручной вызов не включает lean/one-erase Quick-стратегию.

- Адресный тест: два прохода стирания и маркеров по всему безопасному
  пересечению CFI/профиля, а не только по размеру выбранной игры.
  Отказ erase/program/проверки отображения может оставить часть или весь
  этот диапазон изменённым. Старый ROM (включая SAVE, если он расположен
  внутри NOR) не сохраняется.
- Полный тест: те же два прохода, затем шесть проходов стирания, записи
  и проверки найденного физического диапазона [NorFull]. Отказ может
  наступить после любой части этих проходов.
- B до подтверждения — последняя гарантированная UI-отмена без новых
  команд; отказ допуска может случиться после ID, но до erase.
  Опциональный `WriteStop` в циклах маркеров не передан вручную;
  шесть дополнительных проходов полного теста не содержат stop-проверок.

FakeBus: [CoreNor] — обычная/зеркальная геометрия, полный тест,
неизвестный профиль без erase, ошибка программирования. [CoreStop]
проверяет остановку **низкоуровневого** адресного теста с явно переданным
токеном после первого сектора; это не тест поддержки B в standalone UI.

### 2.3 SAVE: SRAM/FRAM

Диагностика → «SAVE: SRAM/FRAM» → A → подтверждение известного
SRAM/FRAM → A → `activeSave(0) → testSram → testSramPasses` [SaveUi],
[SramTest]. Первый `writeSave` относится к пробе алиасов адресов,
то есть пользовательские байты меняются **до** определения ёмкости.
При неустойчивом или ошибочном алиасе тест прекращается, не возвращая
изменённые байты. При успешной пробе шесть шаблонов заполняют физический
диапазон и проверяют всё отображаемое окно. Тип выбирает оператор;
независимого доказательства типа до записи здесь нет.

B в предупреждении — последний гарантированный выход без изменений;
штатный `testSram` не принимает токен остановки. FakeBus: [CoreSave]
проверяет зеркалирование, отсутствие памяти, застрявший байт и очистку.
Предлагаемое дополнительное утверждение: на заполненном отличимыми
данными SRAM принудить отказ самой первой пробы и сравнить исходный
SAVE с конечным, а также проверить отсутствие erase ROM.

### 2.4 SAVE: FLASH и Auto

Диагностика → «SAVE: FLASH» → A → подтверждение известной FLASH → A →
`activeSave(1) → testFlashSave → flashId` [SaveUi], [FlashId].
Первая команда — запрос ID через `writeSave` (командные записи,
чтение ID, reset). На корректной FLASH это не запись payload; на
SRAM/FRAM те же записи являются изменением байтов SAVE. Проверяются
только исходные/возвращённые два байта, поэтому успешный reset не
доказывает сохранность остальных байтов при неверном типе.
Неизвестный ID или reset mismatch прекращает тест до erase, **но не
обязательно до изменения данных**. После допуска первая разрушительная
операция на корректной FLASH — erase чипа; затем шесть проходов для
64 КиБ или семь для 128 КиБ, включая различение банков и проверку
возврата в банк 0 [FlashTest]. Ошибка стирания, программирования,
выбора банка или сверки может оставить SAVE частично/полностью изменённым.

Диагностика → «SAVE: авто» → A → A с подтверждением *обычной* SRAM/FRAM
или FLASH (не EEPROM/спецплата) → `activeSave(2) → testSaveAuto` [AutoSave].
**Первой также идёт FLASH ID-проба**, в том числе на SRAM/FRAM.
Известный FLASH ID ведёт в `testFlashSave` (повтор ID); ненулевой
неподдерживаемый ID или сбой reset останавливает маршрут; нулевой
результат без сбоя ведёт в разрушающий `testSram`.
Auto не является пассивной классификацией. Для обоих пунктов B
до подтверждения — последняя гарантированная отмена; внутри теста
`WriteStop` нет.

FakeBus: [CoreSave] — Auto SRAM/FLASH, неподдерживаемый ID, alias банков;
[BankTests] — ошибки выбора/возврата банков и очистки. Дополнительно
предлагается перехват первой ID-пробы на SRAM с различимым старым
содержимым, отслеживая `saveWrites` и снимок **до** первого erase/
шаблона. Проверять отдельно отказ на корректной FLASH и ошибочный
выбор SRAM как FLASH: отсутствие erase само по себе недостаточно.

### 2.5 SAVE: EEPROM (512 Б / 8 КиБ)

Диагностика → «SAVE: EEPROM» → A → подтверждение известной EEPROM →
A → выбор размера A (512 Б) или X (8 КиБ), B приоритетен →
`activeEeprom → testEeprom → writeBlock → eepromWriteBits` [EeUi],
[EeTest]. Первая активная команда уже несёт данные первого блока;
ожидание ready входит в операцию. Успех выбора размера до команды
не является измерением реальной ёмкости платы. Все шесть шаблонов
пишутся блоками по 8 байт и сверяются. Тайм-аут записи/транспорта
может наступить после изменения блока; запрос чтения
`eepromWriteBits` с последующим ответом — управляющая операция,
не запись payload. B на экране выбора размера — последняя отмена
до любых команд; ручной тест не имеет токена остановки.

FakeBus/EepromBus: [CoreEe], [EeTransport] — оба размера, зеркала,
ready/transport fail, неверный размер. Для нового UI-теста отдельно
проверять B на подтверждении и выборе размера, а также A/X и объём
изменённого SAVE при отказе первого блока. Физический протокол DS
этими тестами не подтверждён.

## 3. «Записать выбранную игру»: ROM, проба буфера, SAVE CLEAR

`pickRom` выбирает и анализирует файл в read-only режиме [Analyze].
Главное меню → «Записать выбранную игру» → A → `flash` [Manual].
До предупреждения проверяются выбранный ROM, `norWindowSafe`,
`canProgram`; требуются надёжный профиль, успешный NOR-тест,
доказанная ёмкость и совместимость SAVE/ROM без RTC [Admission].
Если `canBuffer`, после A на предупреждении имеется ещё выбор A
(слова), X (буфер после пробы), B (отмена). После выбора начинается
сеанс, открывается источник, `beginWrite` устанавливает токен.
`programRom` ещё раз проверяет допуск и повторно анализирует файл
(размер, CRC, SAVE, чтение/seek) до программирования [WriteStart].

| Ветка | Первая разрушающая операция / возможный отказ | Граница остановки |
| --- | --- | --- |
| A: слова (или только word) | Первый erase сектора после чтения соответствующего участка файла. Проверка EOF последнего участка до его erase; возможны уже изменённые предыдущие секторы при изменении файла. Записывается весь выровненный под сектор объём, хвост дополняется FF. | B в предупреждении/выборе — без команд. `stopWrite` до первого erase — без изменения данных, возможен reset. После erase — без отката. |
| X: буфер | `programRomImpl → probeBuffer`: erase сектора 0, word-guards и три буферные пробы. Даже если итог «запись не начата», сектор 0 мог быть изменён пробой. | `BUFFER PROBE` и stop до самой пробы — последняя граница без изменения данных. Далее проверки между завершёнными командами, но не внутри них. |
| Повтор сектора / переход на word | До трёх попыток после неуспешной сверки. При тайм-ауте стирания/word — отказ. Для буфера доказательство стабильности состояния/отдельного guard ограничивает fallback; при недоказанном состоянии — отказ без слепого повторного erase. Возврат к word не восстанавливает предыдущую игру. | stop перед следующей попыткой erase, в циклах записи на границах 4 КиБ, в verify по секторам и на конце. Частично записанное содержимое остаётся. |

Источники: [BufferProbe], [WriteStart], [WriteLoop], [WriteEnd].
Даже финальная сверка ROM/CRC или закрытие исходного файла могут
отказать, когда ROM уже записан. До `SAVE CLEAR` должны пройти
программирование, закрытие источника и проверка stop [ManualClear].

**Отдельной кнопки CLEAR нет**: это автоматическое продолжение
подтверждённой ручной записи, не новый пользовательский выбор.
При SAVE None у выбранного ROM этап пропускается, даже если у
картриджа физически есть SAVE. Иначе последний общий stop до начала
очистки — после `progress("SAVE CLEAR",0,1)`; ROM к тому времени
уже изменён. `canClearSave` проверяет метаданные до SAVE-транзакций
[ClearGate].

| Тип SAVE | Первая разрушающая команда и что может остаться при отказе | Последняя граница отмены |
| --- | --- | --- |
| SRAM/FRAM | `clearSave`: запись FF от первого байта, затем сверка всего mapped window. При несовпадении старая информация уже уничтожена. | Только общий stop до clear; внутри `clearSave` токена нет. B после завершения может отменить общий результат, сохранив PASS самой очистки. |
| FLASH 64 КиБ | `clearSave → eraseFlash → eraseFlashChip`; затем blank-verify. Отказ возможен после erase. | Аналогично SRAM; не прерывается внутри команды/проверки. |
| FLASH 128 КиБ | `clearSave → clearFlash128`: erase, blank-verify банков, отличительный байт-свидетель, проверка переключения/возврата, повторный erase для удаления свидетеля. При отказе SAVE может быть уже пуст или содержать свидетель. | Аналогично SRAM; нет stop внутри всей последовательности. |
| EEPROM | `canClearSave → clearEepromChecked → writeBlock`: первый 8-байтовый блок FF; затем остальные, затем read request + response и сверка. `writtenBytes` считает только завершённые записи с ready; при отказе потенциально изменён и незасчитанный блок. `verifiedBytes` только проверенные блоки. | Дополнительный stop непосредственно до первого блока, затем между целыми write+ready / read request+response. B после последней успешной сверки оставляет PASS очистки, но отменяет общую операцию. |

Источники: [ClearGate], [ClearFlash], [EeClear], [ManualClear].
`clearEeprom` как общий wrapper вызывается без токена, но
`flash` использует проверенный вариант с токеном.
Ошибка или отмена записи/очистки отзывает `cart.romTest.passed`,
так что повтор ручной записи требует нового допуска; запись TXT
после результата не изменяет картридж и не делает откат.

FakeBus: [GateTests] — отказ допуска без новых команд и проба
буфера с игнорированием, ошибкой данных/тайм-аутом; [CoreStop] —
B после целой операции; [SourceTests] — изменение источника;
[MenuBoundary] — B на предупреждении/выборе и отсутствие новых
записей; [CloseTests] — отказ закрытия источника и граница SAVE;
[InitStopTests] — SRAM/FLASH B и ошибки очистки; [EeInitTests] —
остановки EEPROM в ручной записи; [ClearTests] —
противоречивые метаданные дают **ноль** ROM/SAVE/EEPROM операций,
валидные типы проверяются отдельно.

## 4. Повторы, Suite и соседние неактивные действия

- Повтор отдельного диагностического пункта означает новое подтверждение
  и повторную разрушительную проверку, а не восстановление старых данных.
  `idScan` заменяет Cart; `testNor` сбрасывает ROM evidence в начале,
  SAVE-тест заменяет SAVE evidence по результату. Ручные пробы используют
  текущие тип/профиль/результаты из RAM: не являются паспортом физического
  картриджа после его замены [Identify], [NorMarks], [SaveUi], [EeUi].
- «Комплексная проверка»: B — выход; A — чтение + SD; Y — review прошлой
  серии без записи; X — разрушительный Suite [Suite]. Для X нужны обычный
  SD-режим, исправные часы и отсутствие fault, затем L+A на файле
  [Picker]. Отмена выбора файла до L+A — выход без команд. После выбора
  `runSession` создаёт сеанс и запускает SD-gate; отказ SD или
  запрос stop до входа в Quick не допускает картриджных команд
  [SessionStart]. При успехе X делегирует `quickProgramSramFromFile`,
  общий legacy-путь QuickWrite, а не ручной `flash` и не новый
  backup coordinator. После анализа допустимого ROM (SRAM/FRAM или
  явно None) первая активная команда — ID через `quickDetect → idScan`;
  первая разрушительная — проба SRAM/FRAM или, для None, подготовка NOR.
  Повторная проверка источника и stop до этих стадий предшествуют
  изменению данных; предварительный ID при этом уже мог состояться
  [QuickDetect], [QuickEntry], [QuickPrep]. Детальная карта Quick не входит в #204;
  подключение pre-destructive backup — отдельный scope [#88](https://github.com/VomBut/Burn2Slot-Enhanced/issues/88).
- При ошибке заключительного readback после Quick/Suite результат
  записи и NOR-допуск отзываются; автоматического повторного
  программирования или SAVE CLEAR нет [SessionEnd].
- Y после сеанса при разрешённом повторном отчёте создаёт только TXT
  копию; S-guard комплексного отчёта не повторяется. Главное меню
  «Сохранить отчёт» также делает TXT, не запускает тест, а X в
  результатах показывает исходный отчёт [Report], [SessionEnd].
  Analyze, Compare, SuiteRead/Review и стартовый inventory не должны
  менять ROM/SAVE; пункт запуска игры только выводит инструкцию
  о системном меню DS, не программирует картридж [Menu].

FakeBus: [SuiteTests], [MenuBoundary], [ReportTests], [ReadbackFail]
проверяют разные маршруты меню, блокировки, повтор TXT и отказ
readback без дополнительных записей. SD-файлы/отчёты могут изменяться
при этих действиях независимо от картриджа.

## 5. Воспроизведение и остаточные границы

В текущих штатных runner уже есть перечисленные проверки. Запуск
из корня исходников только на host:

```sh
bash .github/ci/host.sh
```

В частности `sh tests/run.sh` включает core, UI/session, write gates
и source identity; `sh tests/run_save_confidence.sh` включает
FLASH banks, SAVE CLEAR gate, EEPROM transport и классификацию/backup.
См. [HostRunner], [CoreRunner], [SaveRunner].
При проверке нового сценария полезно сохранять четыре независимых
вида доказательств: снимки ROM и SAVE (включая массив EEPROM),
счётчики команд шины/erase/program, стадию и причину отказа, а также
результат последующей попытки допуска. Нулевое число erase не равно
нулю команд; PASS проверки не равно сохранению прежнего содержимого.
Для standalone UI отмены и раннего изменения SRAM при ID-пробе выше
предложены дополнительные сценарии — не выдаём их за существующие
UI-регрессии. Аппаратные тайминги и произвольное нестандартное
отображение реальной платы моделью не доказаны.

Вывод для M06: граница сохранения старого содержимого должна
учитывать **самую раннюю** активную/разрушительную пробу, а не только
экран записи ROM или автоматическую очистку SAVE после неё.
В частности, standalone Auto может изменить SRAM уже во время
классификации; отказ не гарантирует прежние данные. Ручное
предупреждение перед отдельным тестом не является backup.
Карта фиксирует текущие границы для последующей интеграции,
не ослабляет ни одного существующего предохранителя и не добавляет
команд или изменений прошивки.

[Inspect]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/diagnostics.cpp#L150-L214
[Menu]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/main.cpp#L883-L940
[SdGate]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/main.cpp#L794-L805
[Suite]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/main.cpp#L778-L793
[Confirm]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/main.cpp#L134-L137
[Controls]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/main.cpp#L88-L108
[Identify]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/main.cpp#L289-L295
[NorUi]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/main.cpp#L296-L310
[SaveUi]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/main.cpp#L311-L319
[EeUi]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/main.cpp#L320-L327
[Analyze]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/main.cpp#L328-L370
[Manual]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/main.cpp#L371-L389
[ManualClear]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/main.cpp#L388-L420
[SessionStart]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/main.cpp#L691-L720
[SessionEnd]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/main.cpp#L731-L777
[QuickDetect]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/main.cpp#L675-L678
[Report]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/main.cpp#L223-L247
[MenuModel]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/include/menu_model.h#L7-L31
[Admission]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/flasher.cpp#L7-L37
[NorMarks]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/flasher.cpp#L133-L203
[NorFull]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/flasher.cpp#L204-L230
[WriteStart]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/flasher.cpp#L435-L477
[BufferProbe]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/flasher.cpp#L348-L418
[WriteLoop]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/flasher.cpp#L475-L513
[WriteEnd]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/flasher.cpp#L514-L542
[QuickEntry]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/flasher.cpp#L636-L654
[QuickPrep]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/flasher.cpp#L557-L599
[SramTest]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/save_test.cpp#L18-L61
[FlashId]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/save_test.cpp#L91-L104
[FlashTest]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/save_test.cpp#L109-L159
[AutoSave]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/save_test.cpp#L160-L168
[ClearGate]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/save_test.cpp#L189-L212
[ClearFlash]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/save_test.cpp#L169-L188
[EeTest]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/eeprom.cpp#L5-L47
[EeClear]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/eeprom.cpp#L48-L86
[Picker]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/arm9/source/file_browse.cpp#L222-L267
[CoreId]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/tests/test_core.cpp#L66-L90
[CoreNor]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/tests/test_core.cpp#L135-L142
[CoreStop]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/tests/test_core.cpp#L181-L213
[CoreSave]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/tests/test_core.cpp#L92-L119
[CoreEe]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/tests/test_core.cpp#L120-L134
[GateTests]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/tests/test_write_gates.cpp#L14-L145
[BankTests]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/tests/test_flash_banks.cpp#L40-L78
[EeTransport]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/tests/test_eeprom_transport.cpp#L61-L102
[SourceTests]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/tests/test_write_source_identity.cpp#L176-L285
[MenuBoundary]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/tests/test_session.cpp#L1388-L1450
[CloseTests]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/tests/test_session.cpp#L657-L727
[InitStopTests]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/tests/test_session.cpp#L728-L808
[EeInitTests]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/tests/test_session.cpp#L920-L994
[SuiteTests]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/tests/test_session.cpp#L1538-L1577
[ReportTests]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/tests/test_session.cpp#L1184-L1277
[ReadbackFail]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/tests/test_session.cpp#L1455-L1507
[ClearTests]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/tests/test_save_clear_gate.cpp#L44-L85
[HostRunner]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/.github/ci/host.sh#L1-L8
[CoreRunner]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/tests/run.sh#L1-L29
[SaveRunner]: https://github.com/VomBut/Burn2Slot-Enhanced/blob/3648f76ea84feeea58215f756a8c3f5f87c1749f/tests/run_save_confidence.sh#L1-L31
