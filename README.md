# Multithreaded 3D Rasterizer (CPU)

## Features
- Triangle rasterization with edge functions
- Perspective-correct interpolation (depth, UVs, normals)
- Back-face culling and Z-buffering
- Texturing + simple Lambertian lighting
- Multithreaded tiled rendering using `QThreadPool`

## Notes
- Uses screen-space tiling to safely parallelize rasterization
- Writes directly to a raw framebuffer for performance

inside stable-fast-3d:
python stable-fast-3d\run.py stable-fast-3d\demo_files\examples\see.png --output-dir scenes\0 --remesh_option none
