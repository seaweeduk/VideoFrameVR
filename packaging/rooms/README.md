# Baked rooms

`screening.room` is a six-seat home cinema. `cinema.room` has ten rows of
seventeen seats facing a 16 × 9 m screen. `independent_cinema.room` has six
rows of nine seats facing a 10 × 5.625 m screen. The renderer takes one indexed
mesh and one atlas. The movie is drawn separately. Leave the screen wall dark
and clear of furniture, including at the edges of a curved screen.

Grand cinema (`grand_cinema.room`) has a 27 × 18 m mount. The centre seat
in row F faces the screen from 18.4 m away. A 16:9 film uses the full width.

`drive_in.room` has seven viewpoints facing a 20 × 11.25 m screen. The
centre convertible has two seats. Each side convertible has one bench.
There are also two lawn chairs and a seat in the pickup bed. The sky and
the desert are part of the same mesh as the vehicles.

Hollywood Hills (`hills.room`) has three seats facing a 3.8 m wide TV in a
glass house with an infinity pool above Los Angeles at night. Its furniture,
plants and most materials come from [Poly Haven](https://polyhaven.com/) and
[ambientCG](https://ambientcg.com/), all under CC0. It has shaders of its
own.

Snow Lodge (`lodge.room`) has five seats on and before the porch of a cabin,
facing a 12 × 6.75 m screen in a snowy clearing. Most of its materials come from
Poly Haven and ambientCG too, under CC0. It has shaders of its own.

## Export a room

1. Work in metres. Centre the default seat at X = 0. Set each seat's
   eye height **0.75 m above the cushion under the viewer's hips**.
   Check the finished mesh across a small patch there, away from the raised
   front edge and side bolsters. Place the eyes far enough forward to turn
   and look over either shoulder. Aim for about 0.30 m from the eyes to
   the upper backrest, measured horizontally 0.60 m above the cushion.
   The screen mount uses the room origin, independent of the eye position. Export
   triangles as `name.obj`, +Y up, looking down -Z, counterclockwise from the
   visible side. Apply transforms. Give every face UVs in the unit square.
   Use positive indices. Normals and materials are not read. The optional
   extension to each `v x y z` line is ten linear weights: house (0 to 2),
   accent (0 to 1), then eight screen contributions (nonnegative,
   total at most 2). Without weights only the house lights affect the vertex.
   Optionally follow these weights with the surface tint for diffuse light
   (linear RGB from 0 to 1, default white). For rounded edges then append
   `metal` or `leather`, the outward normal in degrees in the XZ plane
   (0 along +X, 90 along +Z) and the highlight strength (0 to 1).
   Keep moving highlights out of the bake. For example,
   `v 1 -0.5 0 1 0 0.01 0.03 0.04 0.02 0.02 0.06 0.08 0.04 1 0.4 0.2 leather -90 0.5`
   faces the screen. On surfaces that can see a flat screen, use
   `satin y 0.5` for a horizontal plane or `satin x 0.5` for a side wall
   instead. Choose `satin` for wood, `lacquer` for clear coat, `brushed`
   for a narrow strip of metal or `fabric` for a soft grazing sheen.
   Grain runs horizontally on a shelf and vertically on a side wall.
   The last number controls the strength of the blurred picture
   reflection (0 to 1). Fade it out where the screen is obscured.
   Subdivide broad surfaces wherever the spill changes
   direction. The screen is sampled in four columns and two rows.
   Space vertices near it at most half a
   column apart to keep the falloff smooth. Export furniture before
   walls so depth testing can skip atlas reads behind the furniture.
   In rooms using `batched()`, put rear seats and parts below the usual
   sightline first. Each group of 64 triangles wholly outside the eye's
   view is skipped.
2. Bake with a black screen. Split the illumination into dimmable house
   lights and accents, both multiplying the same atlas colour. Accents are
   permanent unless the room uses staged dimming (Home cinema). For staged
   rooms the first weight follows the spots and the second follows the
   slower cove and path lights. Their sum is the fully lit gain. At playback
   they retain 0.8% and 2.75% of their full power respectively.
   For each of the eight screen patches (top left to bottom right, by row),
   bake the response to that white patch alone, including occlusion and
   bounce. Their sum is the response to a full white picture. Pad islands
   for mip filtering. Save as `name.tga`, uncompressed 32-bit, straight sRGB
   colour with a linear mask in alpha for how much of the screen's light
   reaches each surface. Alpha is never transparency.
3. Place `name.json` beside those files. Give each seat a permanent ID and
   its eye position. Put the recommended view first. This is the default,
   the seat marked with a star while choosing a chair and the destination
   of **Use recommended seat**. The menu can return there even from a seat
   with an obstructed view of that chair. Place `target` just
   above the centre of the cushion, where the pointer ring should appear.
   `half_extent` gives the X, Y and Z radii of the selection ellipsoid
   around that point, in exported metres. The corners of its bounding box
   are outside the target. Where seats overlap in view, aiming closer to
   a seat's centre selects it.

   ```json
   [
     {"id":"front-centre","eye":[0,0,0],"target":[0,-0.59,-0.08],"half_extent":[0.45,0.34,0.43]},
     {"id":"rear-centre","eye":[0,0.64,1.97],"target":[0,0.05,1.89],"half_extent":[0.45,0.34,0.43]}
   ]
   ```

4. Run `python3 packaging/rooms/pack.py path/to/name` to make `path/to/name.room`.
   The packer joins position and UV indices, sets the image origin to the
   top left and bounds the space around each seat for frame reuse. Split
   large diagonal faces if their bounding boxes reach the eyes.
   The packer also traces each seat's sightline to every other target.
   If a chair back hides the cushion, the ring appears on the first visible
   surface along that line. A ring more than half a cushion width to the side
   or a full cushion depth away is too far from its chair, so the pointer
   skips that destination. Check that every seat can be reached and left,
   including via intermediate seats, and repack after moving furniture or
   changing the seat list. The file stores these
   ring positions after the seats, one row per viewer in seat order.
   Drive-in uses the cushion for the two rings inside the centre car and
   a higher sightline over the doors when pointing in from outside.
5. Compress its atlas. This writes the file the app reads:

   ```sh
   g++ -O3 -ffp-contract=off -fopenmp packaging/rooms/compress.cpp -o /tmp/compress-room &&
     /tmp/compress-room path/to/name.room packaging/rooms/name.room
   ```

   The same input always gives the same file. Keep the one from step 4: later
   changes start from it, never from a compressed one.
6. Add the compressed file to `room_files` in `CMakeLists.txt`, embed it with
   `EMBED_ROOM` in `src/room_asset.cpp` and register it in `roomAsset`.
   Give it a `RoomScreen`: width, height, distance down -Z,
   elevation and curve. The screen is centred on X = 0. Size the backing
   to cover the full mount and check both bottom corners from every seat.
   Append its stable name to `environment.h` and its display
   name to the environment strings. The build needs only the compressed file.
   Add its 804 × 452 JPEG to `cards/` and its entry to `src/room_asset.cpp`.
   The previews and their screen illustrations are original VideoFrameVR
   artwork, GPL-3.0-only.
