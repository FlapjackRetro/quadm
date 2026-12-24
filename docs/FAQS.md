# Frequently Asked Questions

In which I attempt to anticipate and answer most questions I think people would ask.

## Q: Why did you pick these four games for QuadM? Why not Metroid 1 and Metroid 2?

I chose the games based on the fact they do represent the first four Metroid games, but are 
all of a similar vibe, art design, gameplay mechanic, and most importantly, color palette. 

Getting sprites to work cross-game meant needing to have games that could represent colors 
roughly the same, with Super Metroid being the most problematic of all four. 

Furthermore, the four games have control schemes and game physics that are roughly similar, 
meaning that it should hopefully be easy for a practiced player to pivot between them. 

## Q: How do I get started playing QuadM?

Follow the setup guide [SETUP.md](SETUP.md) for Windows users. Linux users will get their own 
guide in a future update (or when a Linux user who wants to try QuadM actually materializes).

## Q: I'm playing the game and totally lost on what to do next. How am I supposed to win?

QuadM is built on the assumption that the player is familiar with randomizers in general, as 
well as the casual progression of each of the four games. Furthermore, each of the four games 
has a skill assumption that the player selects when starting the seed. The player may be required 
to execute a trick to progress (such as a wall jump, a bomb jump, a hell run, etc.).

If the issue is more that you aren't able to find a check, use the PopTracker packs that were 
created for each of the four games, which are documented in [SOURCES.md](SOURCES.md). The pack names 
are similar to the names used when naming the checks in QuadM (and will be in many cases identical) 
so find the check and use its location to determine for yourself what it will take to navigate to it.

If the issue is that you don't understand your goals, if you picked the defaults, they likely are 
(in order of the games):
- defeat Mecha Ridley (potentially after defeating the four bosses, if you picked the option)
- obtain 46 Metroid DNA and defeat Queen Metroid
- defeat the golden 4 and Mother Brain
- obtain 5 Infant Metroids and confront SA-X, then crash the station

If you are still completely lost, each seed generates a spoiler log in userdata/slots.

## Q: I'm playing in AM2R and defeated a Metroid, but got no in-game or terminal message on the item, and of course there was no sprite. What did I just get?

AM2R specifically will not tell you if you obtained an item meant exclusively for AM2R. So, you likely 
picked up one of:
- Missile
- Super Missile
- Power Bomb
- Energy Tank
- Metroid DNA

## Q: I've accidentally softlocked myself, how do I get out of here?

- Zero Mission: pause, then use L to warp to the beginning.
- AM2R: pause, dismiss the map, select settings and return to last save (or return to ship).
- Super Metroid: press L + R + Select + Start together to return to the ship.
- Fusion: pause, then use L to warp to the beginning.

You may end up having to recollect an item for that game specifically, though in some cases 
you will get to keep any items you collected before getting softlocked.

## Q: I'm a streamer and want to capture QuadM in OBS, how do I do that?

QuadM provides a PopTracker pack as part of installation, located in userdata/tracker. You can use it 
as part of your overlay to show your audience the collected items.

As for capturing QuadM itself, you will need to use a Display Capture over the QuadM window and crop it 
down to the exact window. This is because AM2R is its own application and sits in the background or foreground 
depending on if you're currently playing it or not. I have made sure that AM2R occupies the same space 
on the screen, so a single Display Capture should suffice.