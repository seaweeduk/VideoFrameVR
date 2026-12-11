# Baked rooms

`screening.room` is an original six-seat room. The renderer takes one indexed
mesh and one atlas. The movie is drawn separately. Leave the screen wall dark
and clear of furniture, including at the edges of a curved screen.

## Export a room

1. Work in metres. Put the eyes of the default seat at the origin. Export
   triangles as `name.obj`, +Y up, looking down -Z, counterclockwise from the
   visible side. Apply transforms. Give every face UVs in the unit square.
   Use positive indices. Normals and materials are not read. The optional
   RGB on each `v` line gives the fraction of light that dims, then the
   screen spill from the left and right halves. Use linear weights in
   [0, 1], with green and blue totalling at most 1. The default is
   `1 0.5 0.5`. Use `0 0 0` for permanent accent lights. For rounded edges
   append `metal` or `leather` and the direction of the outward normal in degrees in
   the XZ plane (0 along +X, 90 along +Z). Keep the highlights out of
   the bake on these edges: the shader moves them with the eye. For example,
   `v 1 -0.5 0 1 0.1 0.3 leather -90` faces the screen. Subdivide broad
   surfaces wherever the spill changes direction. The screen is sampled
   in four columns and two rows. Space vertices near it at most half a
   column apart to keep the falloff smooth. Export furniture before
   walls so depth testing can skip atlas reads behind the furniture.
2. Bake the finished lighting, including shadows, into one atlas. Pad islands
   for mip filtering. Save as `name.tga`, uncompressed 32-bit, straight sRGB
   colour with a linear mask in alpha for how much of the screen's light
   reaches each surface. Alpha is never transparency.
3. Place `name.json` beside those files. Give each seat a permanent ID, its
   eye position, and the centre and half dimensions of a box on the cushion.
   Positions are in exported axes. The first seat is the default.

   ```json
   [
     {"id":"front-centre","eye":[0,0,0],"target":[0,-0.59,-0.08],"half_extent":[0.45,0.34,0.43]},
     {"id":"rear-centre","eye":[0,0.33,1.97],"target":[0,-0.26,1.89],"half_extent":[0.45,0.34,0.43]}
   ]
   ```

4. Run `python3 packaging/rooms/pack.py path/to/name` to make `name.room`.
   The packer joins position and UV indices, sets the image origin to the
   top left and bounds the space around each seat for frame reuse. Split
   large diagonal faces if their bounding boxes reach the eyes.
5. Build in the packed file alongside `screening.room` and register it in
   `roomAsset`. Give it a `RoomScreen`: width, height, distance down -Z,
   elevation and curve. The screen is centred on X = 0. Size the backing
   to cover the full mount and check both bottom corners from every seat.
   Append its stable name to `environment.h` and its display
   name to the environment strings. The build needs only the packed asset.
