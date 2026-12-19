# Grimpe

Original two-button tower climber for Sailfish OS, in the spirit of Nebulus
(SDL2, C, no assets: everything is drawn with rectangles and circles and the
sounds are synthesized).

- Portrait. Hold the left half of the screen to turn the tower left, the
  right half to turn it right; both sides together jump one floor up. Arrow
  keys and space work too.
- Climb the tower past its patrolling enemies, collect stars (+100) and
  extra lives. Reach the top to clear the tower: the next one is taller and
  the enemies faster. Touch an enemy and you fall to the bottom.
- Leaving the app pauses the game. Best score in
  `~/.local/share/grimpe/grimpe/best.txt`.

Build and install: `./deploy.sh` (phone IP in the unversioned `.phone`).