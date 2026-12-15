# Robin Hood — C++ browser build

The game remains written in C++ (raylib). GitHub Actions compiles it with
Emscripten into a **single `robin_hood.html` file**.

## Build it using GitHub

1. Download and unzip this project package.
2. On GitHub, create a new **public or private** repository (for example,
   `robin-hood-game`).
3. Open the new repository and choose **Add file → Upload files**.
4. Upload the contents of this folder, including the hidden `.github` folder.
   Make sure `main.cpp` is at the repository root and the workflow is at
   `.github/workflows/build-web.yml`.
5. Commit the upload to the `main` branch.
6. Open the repository's **Actions** tab. Select **Build Robin Hood for the
   browser** and wait for the run to finish.
7. Open the completed run. Under **Artifacts**, download `robin-hood-html`.
   Unzip it; it contains `robin_hood.html`.

## Notes

- `main.cpp` is the merged C++ game source: the stylized young Robin Hood and
  the varied pine/oak/birch tree models are both in this file.
- GitHub Actions downloads raylib 5.5 and uses Emscripten to compile the C++.
- The workflow requests Emscripten's single-file output so the game is
  delivered as one HTML file rather than a separate `.wasm` file.
- The existing uploaded HTML is not reused because it contains the old
  compiled game.
- This project package has not been compiled in this environment. If the
  GitHub Actions build reports an error, share the failed log and I can adjust
  the build configuration.
