# Weather forecast

The forecast for a city or a US ZIP code. Data comes from [Open-Meteo](https://open-meteo.com), which needs no key and is free for non-commercial use. Place data is from GeoNames.

```
factory run samples/weather/main.fact --allow-net=geocoding-api.open-meteo.com,api.open-meteo.com -- 10001
factory run samples/weather/main.fact --allow-net=geocoding-api.open-meteo.com,api.open-meteo.com -- "Portland, Maine"
```
