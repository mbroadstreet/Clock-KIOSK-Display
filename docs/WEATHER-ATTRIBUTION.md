# Weather data, licensing and privacy

For live or derived/cached Open-Meteo data, F1 displays **Weather data by
[Open-Meteo](https://open-meteo.com/), [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)**.
Include that credit in documentation, screenshots and releases that redistribute
the data. Identify transformations (e.g. Fahrenheit conversion, WMO labels,
rounding and derived forecast labels) where data is redistributed. The local
moon calculation is not provided by Open-Meteo.

Open-Meteo's data license and hosted API access terms are different. The free
hosted endpoint is for non-commercial use under the [API terms](https://open-meteo.com/en/terms).
`commercial_redistribution = true` is fail-closed for the free hosted endpoint;
it is not an opt-in to paid access or permission to ship commercially. Before
any commercial redistribution, review both the data/asset obligations and the
applicable API plan and endpoint with the Owner. M4 must not silently reroute or
embed credentials. Offline file data has its own provenance and attribution.

The default 1500-second cadence is approximately 58 forecast requests per day
per continuously running instance (before restarts, manual refresh, retries or
optional geocoding). Cooldown, coalescing and capped backoff bound bursts.
No telemetry, GeoIP, advertising, tracking, background browser page or third-party
fonts. The provider sees the IP needed for HTTPS, configured coordinates and, if
requested, location query; do not send user profile information. No network in
file/headless mode. LKG and geocoding cache stay private on disk, outside Git.
