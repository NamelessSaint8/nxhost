"""Android build selections for the versions exercised in the game profiles."""
import re
from dataclasses import dataclass

from porter.paths import SRC
from porter.upstream import BuildError


@dataclass(frozen=True)
class Recipe:
    title: str
    version: str
    flags: frozenset[str]
    dlc: tuple[str, ...]

    @property
    def application(self):
        return f'{int(self.title, 16) & ~0xfff:016X}'

    @property
    def program(self):
        return int(self.title, 16) & 0xfff

    def as_dict(self):
        return dict(version=self.version, application=self.application, program=self.program,
                    flags=sorted(self.flags), dlc=list(self.dlc))


def load():
    path = SRC / 'games/android_recipes.tsv'
    recipes = {}
    for n, line in enumerate(path.read_text(encoding='utf-8').splitlines(), 1):
        if not line.strip() or line.startswith('#'):
            continue
        cells = line.split('\t')
        if len(cells) != 4:
            raise BuildError(f'{path}:{n}: expected title ID, version, flags and DLC IDs')
        title, version, flags, dlc = cells
        recipe = Recipe(title, version, frozenset() if flags == '-' else frozenset(flags.split()),
                        () if dlc == '-' else tuple(dlc.split()))
        if (not re.fullmatch(r'01[0-9A-F]{14}', title) or title in recipes
                or recipe.program > 255 or not re.fullmatch(r'v(?:0|[1-9][0-9]*)', version)
                or recipe.flags - {'fps60', 'debug', 'resplit', 'experimental'}
                or any(not re.fullmatch(r'01[0-9A-F]{14}', tid) for tid in recipe.dlc)):
            raise BuildError(f'{path}:{n}: invalid or duplicate recipe for {title}')
        recipes[title] = recipe
    return recipes
