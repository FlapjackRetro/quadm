# QuadM Randomizer

QuadM combines four Metroid games into one randomizer:

- Super Metroid (SNES)
- Metroid: Zero Mission (GBA)
- Metroid Fusion (GBA)
- AM2R 1.1 (PC)

It offers an offline randomizer and an Archipelago mode, built from one shared logic source.

Players may choose to play: 
- the vanilla games, unrandomized
- single-game randomizers (with items only shuffled within their respective game)
- multi-game randomizers (with items shuffled among all randomized games)
- "shared majors" mode, where select items which are common to all four games become 
single shared copies, and the player must locate the only copy of that major item. 

Players teleport between games at save stations, and may optionally employ hints to attempt to route their
seed more quickly.

## Installation + playing the game

Follow the setup guide [docs/SETUP.md](docs/SETUP.md) in order to get starting playing on Windows.

Linux users will be provided their own release at a future date.

## Docs

- [docs/FAQS.md](docs/FAQS.md): frequently asked questions
- [docs/SETUP.md](docs/SETUP.md): playing QuadM from the Windows release (installing, controls, New Game, AM2R, Archipelago)
- [docs/SOURCES.md](docs/SOURCES.md): the eight community logic sources, versions, licenses and required originals
- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md): planned design and how each source's logic will be extracted
- [docs/DECISIONS.md](docs/DECISIONS.md): settled decisions
- [docs/BUILD.md](docs/BUILD.md): building and running
- [docs/TODO.md](docs/TODO.md): next steps

## Roadmap

QuadM is built and playtested. See [docs/BUILD.md](docs/BUILD.md). Current development is targeting QoL improvments 
as well as optimizing the experience of the randomizer progression.

Exploring adding MapRandomizer as an alternative Super Metroid backend.

Future goal will be to rebuild on the individual disassembly of each game to port the games to PC, no emulator.

## Legal model

QuadM ships code, patches and logic only. Users supply their own copies of all four games:
three US ROMs plus the official AM2R 1.1 release zip. Each file is verified by hash on first run,
and assets are extracted locally. No game data, graphics or map images are ever committed or distributed.

See [docs/SOURCES.md](docs/SOURCES.md) for required hashes.

## Distribution

QuadM's AM2R support patches Multisquared on the player's machine; Multisquared itself is never
included. Its license covers QuadM as an AM2R-related project (the original author's public reply,
docs/DECISIONS.md #34). QuadM ships no game files: ROMs, AM2R and every sprite or patch derived 
from them come from the player.

## License

GPL-3.0. See [LICENSE](LICENSE).
