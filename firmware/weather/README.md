# The weather sheet

One small file for all cities, the same for every Brick, so reading it says nothing about where
the reader is. A Brick is meant to read it at most once an hour and keep only the line of its own
city. The firmware in this repository does not read it yet.

**Weather data from [MET Norway](https://api.met.no), licensed under
[CC BY 4.0](https://creativecommons.org/licenses/by/4.0/).** The job shortens each forecast to one
temperature and one of six skies.

The sheet is remade every hour, but one city is asked for at most once in three hours, as MET Norway
asks for places outside the Nordic region. A city whose requests fail keeps its last answer for nine
hours.

The job is `.github/workflows/weather.yml`, the script `make_sheet.py`, and the cities are in
`../tools/cities.txt`. The sheet is at
`https://bawes-universe.github.io/universe-brick-device/weather.txt`.

## Switching it on

1. Settings > Pages > Source: "GitHub Actions". This publishes the whole Pages site of the
   repository, so nothing else may be published to it without keeping `weather.txt`.
2. Run "weather sheet" once from the Actions tab. It then runs every hour.

## Staying on

GitHub switches timed workflows off in a public repository "when no repository activity has
occurred in 60 days"
([GitHub's page](https://docs.github.com/en/actions/how-tos/manage-workflow-runs/disable-and-enable-workflows)).
Two things try to prevent that. Each run asks GitHub to keep the workflow enabled. And when nothing
has been committed for 30 days, the job makes a one line commit (`alive.txt`) on a branch of its own,
`weather-heartbeat`, so that a rule on `main` cannot refuse it; if it fails, the run still succeeds.

**Neither is proven to stop the 60 day switch-off**: GitHub does not say that either one counts.
If it did stop, the sheet would go out of date; the Actions tab has a button to switch it on again.

## Testing

`python3 test_make_sheet.py` runs the job against a pretend MET Norway on this machine. CI runs it
on every pull request.
