# Super Metroid pickup rooms

QuadM identifies the physical room by its ROM header and each pickup by its PLM address and collection flag. Rearranging rooms changes the seed's area and door connections. The room and pickup IDs travel with the room. The table covers all 100 pickup sites in the two pinned backends.

The VARIA check column is also the key used in placements, hint triggers and existing check ledgers. Player-facing text uses the selected backend's room name. Rooms with multiple pickups also show the backend's check or node to distinguish them. The final column gives MapRandomizer's room and node IDs. The [machine-readable table](../data/patch/maprando-locations.json) is keyed by decimal PLM address.

On Small layouts, only rooms present in the generated map contribute checks and items. A removed vanilla pickup cannot trigger its Super Metroid hint. MapRandomizer's own map-station information follows the selected settings. Shared hints can still fire at another participating game's vanilla check.

| Pickup flag | Room header (PC) | VARIA room | VARIA check | MapRandomizer room | MapRandomizer node | Room/node ID |
|---:|---|---|---|---|---|---|
| 0 | 0x793AA | Crateria Power Bomb Room | Power Bomb (Crateria surface) | Crateria Power Bomb Room | Item | 28/2 |
| 1 | 0x793FE | West Ocean | Missile (outside Wrecked Ship bottom) | West Ocean | Bottom Left Underwater Item | 32/11 |
| 2 | 0x793FE | West Ocean | Missile (outside Wrecked Ship top) | West Ocean | Top Hidden Item (Above Trippers) | 32/9 |
| 3 | 0x793FE | West Ocean | Missile (outside Wrecked Ship middle) | West Ocean | Left Morph Maze Item | 32/10 |
| 4 | 0x795FF | The Moat | Missile (Crateria moat) | The Moat | Item | 7/3 |
| 5 | 0x7965B | Gauntlet Energy Tank Room | Energy Tank, Gauntlet | Gauntlet Energy Tank Room | Item | 31/3 |
| 6 | 0x7975C | Pit Room | Missile (Crateria bottom) | Pit Room | Item | 12/3 |
| 7 | 0x79804 | Bomb Torizo Room | Bomb | Bomb Torizo Room | Item | 19/2 |
| 8 | 0x7990D | Terminator Room | Energy Tank, Terminator | Terminator Room | Item | 20/3 |
| 9 | 0x799BD | Green Pirates Shaft | Missile (Crateria gauntlet right) | Green Pirates Shaft | Right Item | 21/6 |
| 10 | 0x799BD | Green Pirates Shaft | Missile (Crateria gauntlet left) | Green Pirates Shaft | Left Item | 21/5 |
| 11 | 0x799F9 | Crateria Super Room | Super Missile (Crateria) | Climb Supers Room | Item | 29/3 |
| 12 | 0x79A90 | The Final Missile | Missile (Crateria middle) | 230 Missile Room | Item | 17/2 |
| 13 | 0x79AD9 | Green Brinstar Main Shaft | Power Bomb (green Brinstar bottom) | Green Brinstar Main Shaft | Right Etecoon Shaft - Item | 44/11 |
| 14 | 0x79B5B | Spore Spawn Super Room | Super Missile (pink Brinstar) | Spore Spawn Super Room | Item | 63/3 |
| 15 | 0x79BC8 | Early Supers Room | Missile (green Brinstar below super missile) | Early Supers Room | Lower Item | 45/3 |
| 16 | 0x79BC8 | Early Supers Room | Super Missile (green Brinstar top) | Early Supers Room | Top Left Item | 45/4 |
| 17 | 0x79C07 | Brinstar Reserve Tank Room | Reserve Tank, Brinstar | Brinstar Reserve Tank Room | Chozo Item | 46/2 |
| 18 | 0x79C07 | Brinstar Reserve Tank Room | Missile (green Brinstar behind missile) | Brinstar Reserve Tank Room | Right Hidden Item | 46/4 |
| 19 | 0x79C07 | Brinstar Reserve Tank Room | Missile (green Brinstar behind reserve tank) | Brinstar Reserve Tank Room | Middle Visible Item | 46/3 |
| 21 | 0x79D19 | Big Pink | Missile (pink Brinstar top) | Big Pink | Top Item (Above Hopper Pit) | 59/10 |
| 22 | 0x79D19 | Big Pink | Missile (pink Brinstar bottom) | Big Pink | Middle Item | 59/11 |
| 23 | 0x79D19 | Big Pink | Charge Beam | Big Pink | Bottom Chozo Item | 59/12 |
| 24 | 0x79E11 | Pink Brinstar Power Bomb Room | Power Bomb (pink Brinstar) | Mission Impossible Room | Item | 60/3 |
| 25 | 0x79E52 | Green Hill Zone | Missile (green Brinstar pipe) | Green Hill Zone | Item (Through the Pipe) | 54/4 |
| 26 | 0x79E9F | Morph Ball Room | Morphing Ball | Morph Ball Room | Right Item | 38/4 |
| 27 | 0x79E9F | Morph Ball Room | Power Bomb (blue Brinstar) | Morph Ball Room | Left Item | 38/5 |
| 28 | 0x79F64 | Blue Brinstar Energy Tank Room | Missile (blue Brinstar middle) | Blue Brinstar Energy Tank Room | Right Item | 41/4 |
| 29 | 0x79F64 | Blue Brinstar Energy Tank Room | Energy Tank, Brinstar Ceiling | Blue Brinstar Energy Tank Room | Hidden Ceiling Item | 41/3 |
| 30 | 0x7A011 | Etecoon Energy Tank Room | Energy Tank, Etecoons | Etecoon Energy Tank Room | Top Item | 51/5 |
| 31 | 0x7A051 | Etecoon Super Room | Super Missile (green Brinstar bottom) | Etecoon Super Room | Item | 52/2 |
| 33 | 0x7A0D2 | Waterway Energy Tank Room | Energy Tank, Waterway | Waterway Energy Tank Room | Item | 65/2 |
| 34 | 0x7A107 | First Missile Room | Missile (blue Brinstar bottom) | First Missile Room | Item | 40/2 |
| 35 | 0x7A15B | Hopper Energy Tank Room | Energy Tank, Brinstar Gate | Wave Gate Energy Tank Room | Item | 62/2 |
| 36 | 0x7A1D8 | Billy Mays Room | Missile (blue Brinstar top) | Billy Mays Room | Pedestal Item | 43/2 |
| 37 | 0x7A1D8 | Billy Mays Room | Missile (blue Brinstar behind missile) | Billy Mays Room | Hidden Item | 43/3 |
| 38 | 0x7A2CE | X-Ray Scope Room | X-Ray Scope | X-Ray Scope Room | Item | 68/2 |
| 39 | 0x7A37C | Beta Power Bomb Room | Power Bomb (red Brinstar sidehopper room) | Beta Power Bomb Room | Item | 77/2 |
| 40 | 0x7A3AE | Alpha Power Bomb Room | Power Bomb (red Brinstar spike room) | Alpha Power Bomb Room | Chozo Item | 76/2 |
| 41 | 0x7A3AE | Alpha Power Bomb Room | Missile (red Brinstar spike room) | Alpha Power Bomb Room | Hidden Left Item | 76/3 |
| 42 | 0x7A447 | Spazer Room | Spazer | Spazer Room | Item | 71/2 |
| 43 | 0x7A4B1 | Warehouse Energy Tank Room | Energy Tank, Kraid | Warehouse Energy Tank Room | Hidden Ceiling Item | 80/2 |
| 44 | 0x7A4DA | Warehouse Keyhunter Room | Missile (Kraid) | Warehouse Kihunter Room | Hidden Item | 81/4 |
| 48 | 0x7A6E2 | Varia Suit Room | Varia Suit | Varia Suit Room | Item | 85/2 |
| 49 | 0x7A788 | Cathedral | Missile (lava room) | Cathedral | Hidden Item | 91/3 |
| 50 | 0x7A890 | Ice Beam Room | Ice Beam | Ice Beam Room | Item | 109/2 |
| 51 | 0x7A8F8 | Crumble Shaft | Missile (below Ice Beam) | Crumble Shaft | Hidden Item | 111/3 |
| 52 | 0x7A98D | Crocomire's Room | Energy Tank, Crocomire | Crocomire's Room | Item | 122/3 |
| 53 | 0x7A9E5 | Hi Jump Boots Room | Hi-Jump Boots | Hi Jump Boots Room | Item | 89/2 |
| 54 | 0x7AA0E | Crocomire Escape | Missile (above Crocomire) | Crocomire Escape | Item | 121/3 |
| 55 | 0x7AA41 | Hi Jump Energy Tank Room | Missile (Hi-Jump Boots) | Hi Jump Energy Tank Room | Top Left Item | 88/4 |
| 56 | 0x7AA41 | Hi Jump Energy Tank Room | Energy Tank (Hi-Jump Boots) | Hi Jump Energy Tank Room | Top Right Item | 88/3 |
| 57 | 0x7AADE | Post Crocomire Power Bomb Room | Power Bomb (Crocomire) | Post Crocomire Power Bomb Room | Item | 124/2 |
| 58 | 0x7AB3B | Post Crocomire Missile Room | Missile (below Crocomire) | Cosine Room | Item | 126/2 |
| 59 | 0x7AB8F | Post Crocomire Jump Room | Missile (Grapple Beam) | Indiana Jones Room | Item | 127/3 |
| 60 | 0x7AC2B | Grapple Beam Room | Grapple Beam | Grapple Beam Room | Item | 128/3 |
| 61 | 0x7AC5A | Norfair Reserve Tank Room | Reserve Tank, Norfair | Norfair Reserve Tank Room | Chozo Ball Item | 99/2 |
| 62 | 0x7AC5A | Norfair Reserve Tank Room | Missile (Norfair Reserve Tank) | Norfair Reserve Tank Room | Hidden Platform Item | 99/3 |
| 63 | 0x7AC83 | Green Bubbles Missile Room | Missile (bubble Norfair green door) | Green Bubbles Tunnel | Item | 98/3 |
| 64 | 0x7ACB3 | Bubble Mountain | Missile (bubble Norfair) | Bubble Mountain | Bottom Right Item | 97/8 |
| 65 | 0x7ACF0 | Speed Booster Hall | Missile (Speed Booster) | Speed Booster Hall | Hidden Item | 101/3 |
| 66 | 0x7AD1B | Speed Booster Room | Speed Booster | Speed Booster Room | Item | 102/2 |
| 67 | 0x7ADAD | Double Chamber | Missile (Wave Beam) | Double Chamber | Item | 104/4 |
| 68 | 0x7ADDE | Wave Beam Room | Wave Beam | Wave Beam Room | Item | 105/2 |
| 70 | 0x7B283 | Golden Torizo's Room | Missile (Gold Torizo) | Golden Torizo's Room | Top Left Item | 150/3 |
| 71 | 0x7B283 | Golden Torizo's Room | Super Missile (Gold Torizo) | Golden Torizo's Room | Hidden Right Item | 150/4 |
| 73 | 0x7B40A | Mickey Mouse Room | Missile (Mickey Mouse room) | Mickey Mouse Room | Item | 144/3 |
| 74 | 0x7B510 | Lower Norfair Spring Ball Maze Room | Missile (lower Norfair above fire flea room) | Lower Norfair Spring Ball Maze | Item | 146/4 |
| 75 | 0x7B55A | Lower Norfair Escape Power Bomb Room | Power Bomb (lower Norfair above fire flea room) | The Jail | Item | 147/3 |
| 76 | 0x7B5D5 | Wasteland | Power Bomb (Power Bombs of shame) | Wasteland | Item | 138/3 |
| 77 | 0x7B656 | Three Muskateers' Room | Missile (lower Norfair near Wave Beam) | Three Musketeers' Room | Hidden Item | 148/3 |
| 78 | 0x7B698 | Ridley Tank Room | Energy Tank, Ridley | Ridley Tank Room | Hidden Item | 143/2 |
| 79 | 0x7B6C1 | Screw Attack Room | Screw Attack | Screw Attack Room | Item | 151/4 |
| 80 | 0x7B6EE | Lower Norfair Fireflea Room | Energy Tank, Firefleas | Lower Norfair Fireflea Room | Firefleas Item | 145/4 |
| 128 | 0x7CAF6 | Wrecked Ship Main Shaft | Missile (Wrecked Ship middle) | Wrecked Ship Main Shaft | Item | 155/8 |
| 129 | 0x7C98E | Bowling Alley | Reserve Tank, Wrecked Ship | Bowling Alley | Top Right Item | 161/5 |
| 130 | 0x7C98E | Bowling Alley | Missile (Gravity Suit) | Bowling Alley | Bottom Chozo Item | 161/4 |
| 131 | 0x7CAAE | Wrecked Ship East Missile Room | Missile (Wrecked Ship top) | Robot Assembly Line | Item | 168/2 |
| 132 | 0x7CC27 | Wrecked Ship Energy Tank Room | Energy Tank, Wrecked Ship | Wrecked Ship Energy Tank Room | Item | 167/2 |
| 133 | 0x7CDA8 | Wrecked Ship West Super Room | Super Missile (Wrecked Ship left) | Wrecked Ship West Super Room | Item | 159/2 |
| 134 | 0x7CDF1 | Wrecked Ship East Super Room | Right Super, Wrecked Ship | Wrecked Ship East Super Room | Item (Behind the Bomb Wall) | 163/2 |
| 135 | 0x7CE40 | Gravity Suit Room | Gravity Suit | Gravity Suit Room | Item | 162/3 |
| 136 | 0x7CFC9 | Main Street | Missile (green Maridia shinespark) | Main Street | Speed Blocked Item | 172/6 |
| 137 | 0x7CFC9 | Main Street | Super Missile (green Maridia) | Main Street | Morph Tunnel Item | 172/7 |
| 138 | 0x7D055 | Mama Turtle Room | Energy Tank, Mama turtle | Mama Turtle Room | Top Item | 178/2 |
| 139 | 0x7D055 | Mama Turtle Room | Missile (green Maridia tatori) | Mama Turtle Room | Hidden Right Item | 178/3 |
| 140 | 0x7D13B | Watering Hole | Super Missile (yellow Maridia) | Watering Hole | Left Item | 181/2 |
| 141 | 0x7D13B | Watering Hole | Missile (yellow Maridia super missile) | Watering Hole | Right Item | 181/3 |
| 142 | 0x7D1DD | Pseudo Plasma Spark Room | Missile (yellow Maridia false wall) | The Beach | Hidden Item | 179/3 |
| 143 | 0x7D2AA | Plasma Room | Plasma Beam | Plasma Room | Item | 219/2 |
| 144 | 0x7D4EF | West Sand Hole | Missile (left Maridia sand pit room) | West Sand Pit | Top Left - Left Item | 209/3 |
| 145 | 0x7D4EF | West Sand Hole | Reserve Tank, Maridia | West Sand Pit | Top Left - Right Item | 209/4 |
| 146 | 0x7D51E | East Sand Hole | Missile (right Maridia sand pit room) | East Sand Pit | Top Left Item | 208/3 |
| 147 | 0x7D51E | East Sand Hole | Power Bomb (right Maridia sand pit room) | East Sand Pit | Right Item | 208/4 |
| 148 | 0x7D5A7 | Aqueduct | Missile (pink Maridia) | Aqueduct | Top Right Left Item | 183/7 |
| 149 | 0x7D5A7 | Aqueduct | Super Missile (pink Maridia) | Aqueduct | Top Right Right Item | 183/8 |
| 150 | 0x7D6D0 | Spring Ball Room | Spring Ball | Spring Ball Room | Item | 223/2 |
| 151 | 0x7D78F | The Precious Room | Missile (Draygon) | The Precious Room | Top Right Hidden Item | 192/3 |
| 152 | 0x7D7E4 | Botwoon Energy Tank Room | Energy Tank, Botwoon | Botwoon Energy Tank Room | Item | 186/5 |
| 154 | 0x7D9AA | Space Jump Room | Space Jump | Space Jump Room | Item | 194/2 |
