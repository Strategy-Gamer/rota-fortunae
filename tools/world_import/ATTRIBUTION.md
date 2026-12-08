# Elevation and river data attribution

`fetch_region.py` builds region heightmaps from the AWS Open Data **Terrain Tiles** (Terrarium
encoding, `s3.amazonaws.com/elevation-tiles-prod`), produced by the Tilezen/Mapzen "joerd"
project. The tiles merge several public datasets, and the attribution they require is listed at
<https://github.com/tilezen/joerd/blob/master/docs/attribution.md>. Show attribution "in a place
that is reasonable to the medium" (for a game: the credits screen, and the region's metadata).

Sources that cover the regions in this repository (the Aegean and Balkans), and their credit lines:

- **SRTM** (public domain): "SRTM data courtesy of the U.S. Geological Survey"
- **GMTED2010** (public domain): "GMTED2010 data courtesy of the U.S. Geological Survey"
- **ETOPO1** (public domain; not for navigation), used for sea depth: "DOC/NOAA/NESDIS/NCEI >
  National Centers for Environmental Information, NESDIS, NOAA, U.S. Department of Commerce"
- **EU-DEM**: "Produced using Copernicus data and information funded by the European Union -
  EU-DEM layers."

`build_planet.py` doesn't use these tiles. For the whole sim map it uses:

- **ETOPO 2022** (60 arc-second surface elevation, public domain; not for navigation): "NOAA
  National Centers for Environmental Information. 2022: ETOPO 2022 15 Arc-Second Global Relief
  Model. NOAA National Centers for Environmental Information. DOI: 10.25921/fd45-gt74"
- **Natural Earth** 1:10m rivers and lake centre lines (public domain; no credit required, but
  "Made with Natural Earth" is appreciated).

If you fetch a region elsewhere, check the attribution page for that area's sources (Australia,
Austria, Canada, Mexico, New Zealand, Norway, the UK and ArcticDEM each have their own licence
and credit line).

## Licensing notes

- SRTM, GMTED2010, ETOPO1 and ETOPO 2022 are U.S. Government public-domain data. The USGS asks
  for credit when they are redistributed or published.
- The attribution page gives no licence for EU-DEM beyond the credit line above. Copernicus data
  is generally free to use, including commercially, with attribution. Confirm this against the
  Copernicus terms before you ship a commercial build that includes European heightmaps.
- The attribution page itself says each user is "responsible for researching each project to
  follow their license terms". This file records what was checked, and it is not legal advice.

## Combined credit line

> Terrain: SRTM and GMTED2010 data courtesy of the U.S. Geological Survey; ETOPO1 courtesy of
> NOAA NCEI; produced using Copernicus data and information funded by the European Union -
> EU-DEM layers. Tiles via AWS Open Data Terrain Tiles (Tilezen).
> Planet relief: ETOPO 2022 courtesy of NOAA NCEI. Rivers: made with Natural Earth.
