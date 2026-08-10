# MadNES (A crappy NES emulator)

This is a long term side project I was inspired to start after one of the
assignments I did for CMPT 295 (Introduction to Computing Systems) at SFU. In
that project we implemented a few functions to complete a disassembler/simulator
for a subset of RISC-V assembly. I thought it was a pretty fun project, and it
got me thinking: could I adapt/expand this concept to make an emulator for a
game console? Well this is my attempt at exactly that. I'm going to attempt to
implement an NES emulator from scratch in C.

## Project Update

As you can probably tell from the git history here, I have not worked on this
project in a long time until recently. This is largely due to the fact that
researching NES graphics turned out to be a lot more complicated than I had the
time and energy for. However I still really wanted to be able to test out the
CPU emulation side of things, so I have recently decided to vibecode the PPU,
APU, and player input parts of the emulator so that the parts that I did work on
are usable besides just printing out CPU instructions.

As of today, the emulator is _technically_ fully functional, but not on the main
branch. I still want to do all my research and implement all of these things
myself at some point, I just don't know when that is, so I have relegated the
working vibecoded project to its own
[vibecoded](https://github.com/Shock9616/MadNES/tree/vibecoded) branch to keep
it isolated from the parts of the project that are entirely my code. I also have
not and will not look at the generated code at all, so that when I do get around
to implementing everything myself, it will be entirely my code and not
influenced by the LLM's decisions.

All this to say, if you want to try the project out for yourself, clone the
repository, checkout the vibecoded branch, and then continue with
building/running as usual. The main branch will still build/run, but it will not
show graphics, play audio, or accept input until I implement that functionality
myself sometime in the future.

## Goals of this project

This is a very ambitious project, so only time will tell how far I actually get,
but these are my goals for this project in roughly the order I plan to achieve
them in:

- [x] Create a disassembler for 6502 assembly
- [x] Create C implementations for all 56 instructions to emulate a normal 6502
      program (i.e. no graphics/sound/etc.)
- [x] Write unit tests for all the instructions (probably should've done that
      while implementing them :sweat_smile:)
- [x] Implement a parser for the iNES ROM format
- [ ] Begin researching NES graphics and maybe try to get some simple homebrew
      applications running
- [ ] Same thing for audio
- [ ] Figure out how to emulate controller input (probably just from the
      keyboard)
- [ ] Play the OG Super Mario Bros. on a homemade emulator! (probably after a
      LOT of debugging)

I feel fairly confident in my ability to complete the first 2 goals, so I'm
aiming for those for now and will reassess once I feel satisfied with them.
Playing a retail NES game feels _very_ daunting right now, but if I can make it
work that would be pretty awesome! However, if I don't get all the way there,
I'll still see this project as a win as it's going to teach me a lot about
low-level computing, which I think is valuable regardless of what field I
actually end up programming in.

## Non-goals of this project

This is purely an experiment to see if I _can_ do it. I have no plans whatsoever
to make this user-friendly or create releases or anything. There are _plenty_ of
excellent NES emulators out there already that will work 1000000x better than
this project ever will, and that's ok.

Update: Due to a lack of understanding of how the NES actually works, I assumed
that I could get away with just implementing the 6502 instructions and that
would be all I need. After a bit of preliminary research though, I have found
out that there's more to it than just the 6502, which I probably should've
guessed. Because of this, I will have to implement a parser for the iNES ROM
format, which will make this a lot more "user-friendly" than I originally
planned :sweat_smile:

I also don't plan on making this cross-platform at all. This is a purely "it
works on my machine" project.

## Usage

If you decide you want to try using this project, here are the steps to
build/run it. The only prerequisites should be `clang` and `make`.

1. Clone the repository (obviously)
2. `cd /path/to/repo/ && make`
3. The binary will be outputted to `./build/bin/nes`.

Just run this file with the appropriate flag and a path to a file that is
formatted like the one above. For example, to disassemble the file I made to
test the `LDA` instruction, run this command:

```
./build/bin/nes -d ./input/d_tests/lda.input
```

and you should get the output

```
LDA  #$01
LDA  $02
LDA  $03,X
LDA  $0405
LDA  $0607,X
LDA  $0809,Y
LDA  ($0a,X)
LDA  ($0b),Y
```

Similarly, you can run any of the test input files like this:

```
./build/bin/nes -r ./input/snake.input
```

and you'll get and output like this:

```
-------- Debug Output --------
     A=$1f  X=$ff  Y=$00
      SP=$fb  PC=$0735
          NV-BDIZC
          00110011
------------------------------
```

This output shows the contents of the A, X, and Y registers, the Stack Pointer
(SP), the Program Counter (PC), and the processor status flags, allowing you to
verify that the program at least did _something_.

Finally, if you want to run the emulator in its entirety, use the -e flag like
this:

```
./build/bin/nes -e /path/to/rom/file.nes
```

You can also add `-i` at the end to print out all CPU instructions being run,
however this adds _significant_ overhead and slows the emulator way down, so
don't do this unless you're more interested in the code being run than the game
itself.
