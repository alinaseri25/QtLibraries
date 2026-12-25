# JalaliDate (`QDATEJALALI`)

Small, dependency-light Qt Core helper that converts between the Gregorian
(Miladi) and Jalali (Shamsi / solar Hijri) calendars and exposes Persian and
English month and weekday names. It is a single `QObject` class implemented with
lookup tables — no Qt SQL, widgets or external libraries are needed.

## Files

| File              | Class         | Purpose                                          |
|-------------------|---------------|--------------------------------------------------|
| `qdatejalali.h`   | `QDATEJALALI` | Public API, tables and stored date fields        |
| `qdatejalali.cpp` | `QDATEJALALI` | Conversion algorithms and localized name lookups |

## Requirements

- Qt Core (`QObject`, `QDate`). `ProcNow()` also uses `QDateTime`.
- `Q_OBJECT` is used, so **AUTOMOC must be enabled** in the consuming project.
- C++11 or newer.

## Integration

```cmake
target_sources(app PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../QtLibraries/JalaliDate/qdatejalali.cpp
)
target_include_directories(app PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../QtLibraries/JalaliDate
)
target_link_libraries(app PRIVATE Qt6::Core)
```

## API

### Date input

| Member | Description |
|--------|-------------|
| `bool SetMiladiDate(int year, int month, int day, int dayOfWeek = 0)` | Set a Gregorian date and convert to Jalali. |
| `bool SetMiladiDate(QString "YYYY/MM/DD")` | String overload; returns `false` and resets the date on malformed input. |
| `bool SetShamsiDate(int year, int month, int day, int dayOfWeek = 0)` | Set a Jalali date and convert to Gregorian. |
| `bool SetShamsiDate(QString "YYYY/MM/DD")` | String overload; returns `false` on malformed input. |
| `bool ProcNow()` | Loads the current local date (via `QDateTime`) and converts it. |

### Date output

| Gregorian (Miladi)                     | Jalali (Shamsi)                        |
|----------------------------------------|----------------------------------------|
| `int getdaymi()`                       | `int getdaysh()`                       |
| `int getmonthmi()`                     | `int getmonthsh()`                     |
| `QString getmonthmistring()` (English) | `QString getmonthshstring()` (Persian) |
| `int getyearmi()`                      | `int getyearsh()`                      |
| `QString getdayofweekmi()` (English)   | `QString getdayofweeksh()` (Persian)   |

## Example

```cpp
#include "qdatejalali.h"

QDATEJALALI date;

date.SetMiladiDate(2024, 3, 20);                                       // converts to Jalali
qDebug() << date.getyearsh() << date.getmonthsh() << date.getdaysh();  // 1403 1 1
qDebug() << date.getmonthshstring();                                   // "فروردین"

date.SetShamsiDate(QStringLiteral("1403/01/01"));
qDebug() << date.getyearmi();                                          // 2024

date.ProcNow();                                                        // today, both calendars
```

## Behaviour notes and gotchas

- **Internal storage** keeps years offset: `1300` for Shamsi and `2000` for
  Miladi. Getters add the offset back.
- Setting one calendar immediately recomputes the other, so both getter families
  are always valid after a successful set.
- String overloads parse the exact `"YYYY/MM/DD"` layout (split on `/`). Any
  other layout resets the stored date and returns `false`.
- `dayOfWeek` follows the Qt convention: `1 = Monday … 7 = Sunday`. Pass
  `QDate::dayOfWeek()` with the date, otherwise weekday name getters fall back
  to their error string (`"Error"` / `"Error %1"`).
- The conversion is a compact table-driven algorithm tuned for modern dates
  around the 1300/2000 decade. Treat it as a practical UI helper, not an
  astronomical reference converter.
- The getters are non-const, so an instance must be non-const to read values.

