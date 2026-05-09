Chrono Rift - CS2006 OS Spring 2026
Group: BCSE_23P-0686_AhmarAli_22i-1084_SaadAhmed

Build and Run Instructions

1. Build the Docker image (do this once from inside the submission folder):
   docker build -t chrono-rift-env .

2. Start the container (Linux):
   xhost +local:docker
   docker run -it --rm -e DISPLAY=$DISPLAY -v /tmp/.X11-unix:/tmp/.X11-unix -v $(pwd):/app chrono-rift-env

   Or on macOS with ncurses (no display flags needed):
   docker run -it --rm -v $(pwd):/app chrono-rift-env

3. Inside the container, build everything:
   make

4. Run all three processes:
   ./arbiter & ./hip & ./asp &

   Or in separate terminals for cleaner input:
   Terminal 1: ./arbiter
   Terminal 2: ./hip
   Terminal 3: ./asp

   The arbiter handles all display and game state. hip handles player input. asp controls NPCs.

5. Stop everything:
   kill %1 %2 %3
   OR press 0 in the hip turn menu to quit (sends SIGTERM to arbiter).

Architecture Overview

arbiter: Central game authority. Owns shared memory lifecycle, scheduling loop,
         deadlock monitor thread, and ncurses rendering thread. Forks hip and asp.

hip: Human Interfacing Process. Multi-threaded - one pthread per player character.
     Only the thread matching the currently active player processes input.
     Communicates to arbiter via shared memory player_action struct.

asp: Automated Strategic Process. One pthread per enemy NPC. Handles stun via
     SIGUSR1 (sleeps 3s), ultimate pause via SIGUSR2/SIGCONT.
     Communicates to arbiter via shared memory npc_action struct.

IPC: All IPC uses POSIX shared memory (/chrono_rift_state). No pipes anywhere.
Sync: unnamed semaphores in shared memory (sem_init pshared=1).
Signals: SIGUSR1=stun, SIGUSR2=ultimate pause, SIGCONT=resume, SIGTERM=quit, SIGALRM=ultimate timer.

Roll number seed: 23P-0686 -> 230686 (used for all srand() calls).
Stats seeded from roll number as per spec:
  Player HP = 230686 + rand(100..1000)
  Enemy HP  = 86 + rand(50..200)
  Player dmg = last digit (6) + 10 = 16
  Enemy dmg  = second last digit (8) + 10 = 18
  Player speed = 100 / party_size
  Enemy speed  = rand(10..30)
