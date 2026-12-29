# Alternative data: ship tracking, satellite images, geopolitical risk

Fincept Terminal brings alternative data into the same desktop app as your charts: vessel tracking, satellite imagery, conflict events, trade policy and humanitarian data. Use it to follow supply chains, commodities and country risk.

![Geopolitical risk monitor in Fincept Terminal](../../images/Geopolitics.png)

## Sources

| Topic | Source | Script | Key |
|---|---|---|---|
| **Ship tracking (AIS)** | AISStream | `aisstream_data.py` | Yes |
| **Fishing and port activity** | Global Fishing Watch | `global_fishing_watch_data.py` | Yes |
| **Satellite images of Earth** | NASA GIBS | `nasa_gibs_api.py` | No |
| **Sentinel satellite images** | Sentinel Hub | `sentinelhub_data.py` | Yes |
| **Satellite positions** | N2YO | `n2yo_satellite_data.py` | Yes |
| **Earth observation systems** | WMO OSCAR | `oscar_data.py` | No |
| **Conflict events** | ACLED | `acled_data.py` | Yes |
| **Humanitarian data** | HDX | `hdx_data.py` | No |

```bash
cd fincept-qt/scripts
python nasa_gibs_api.py list-layers
python hdx_data.py search_datasets climate
```

## Screens

- **Maritime:** vessels and ports on a map. Vessel positions need a free Fincept account and use credits.
- **Geopolitics:** conflict monitor, trade analysis and humanitarian data.
- **Relationship Map:** how companies, owners and suppliers connect.
- **Surface Analytics and Economics:** commodity curves and prices to compare with events.

## What people use it for

- Tanker and bulk traffic beside oil and commodity prices
- Tariff changes beside the shares of exporters
- Drought or crop images beside agricultural futures
- Conflict events beside a country's currency and bonds

## Questions

**Is vessel tracking free?** The app is. AISStream asks for its own key, and the Maritime screen uses Fincept credits.

**Is the data live?** Ship positions are close to live where receivers exist. Satellite images are usually hours or days old.

[Back to Fincept Terminal](../../README.md) · [Economic data APIs](free-economic-data-api-fred-imf-world-bank.md) · [AI agents for geopolitics](ai-stock-analysis-agents.md)
