# Bundled country and time zone data

`country_zones.h` contains country and territory names from IANA's
`iso3166.tab` and country-to-Windows-time-zone mappings from Unicode CLDR 48.
The header is compiled into the executable. No data downloads occur while
building or running the application.

- CLDR mapping: https://github.com/unicode-org/cldr/blob/release-48/common/supplemental/windowsZones.xml
- CLDR license: Unicode License V3, reproduced in `LICENSE-UNICODE.txt`.
- IANA country list: https://data.iana.org/time-zones/tzdb/iso3166.tab
- IANA tzdb version is recorded in `country_zones.h`; this file declares its data public domain.

Coverage follows the 249 ISO 3166 country and territory codes in IANA's list.
Each CLDR IANA location is a separate choice; several locations may map to the
same Windows time zone. City labels come from the final component of the IANA
identifier, with underscores replaced by spaces. Some names retain upstream
spellings. This is a practical geographic list, not a statement on sovereignty.

Bouvet Island and Heard Island & McDonald Islands have no mapping in CLDR 48.
They are included without a clock rather than assigning an assumed time zone.
If a mapped zone is not installed on Windows, its choice is still listed and
clearly marked unavailable.

Conversions use installed Windows rules, not a bundled IANA rules engine. These
mappings are intended for present-day clocks, not historical date conversion.
Windows and CLDR data can change as governments change time zone rules; update
the operating system and refresh the bundled mapping when needed.

Continent assignments are derived from Unicode CLDR 48 territory containment:
https://github.com/unicode-org/cldr/blob/release-48/common/supplemental/supplementalData.xml
This data is covered by the included Unicode License V3. The app uses Africa,
Asia, Europe, North America, Oceania, and South America geographic groups, with
Antarctica (AQ) shown separately. Central America and the Caribbean are grouped
under North America. Each country or territory appears in one geographic group;
transcontinental countries are not duplicated.