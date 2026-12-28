**Fixed: CUDA for the offline AI**
- The CUDA engine now downloads completely. Before, most of its parts were skipped and the AI ran on the processor, which is very slow
- Setup really installs CUDA when you tick it, and checks that it starts on your PC
- If only some parts are there, setup and Preferences > Local Models download just the missing ones
- If CUDA can't start, the AI uses DirectML on your graphics card instead, and Local Models tells you
- CUDA needs less graphics memory for Describe a Change and Generative Fill
