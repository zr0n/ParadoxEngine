# Portal

Portal-style portals (two cameras + render targets). The C++ class `APortal` handles the
render-target capture, the camera mirroring math and the teleport. Two things must be set up
in the editor.

## 1. Portal material (`M_Portal`)

The capture camera renders the linked portal's view at the *same FOV and aspect as the player*,
so the resulting texture lines up 1:1 with the screen. The surface must therefore sample the
render target with screen-space UVs, not the mesh UVs.

- Material Domain: Surface, Shading Model: **Unlit**, Two Sided: optional.
- Add a **Texture Sample** node, convert it to a **Texture Parameter 2D** named exactly `PortalTexture`.
- Add a **ScreenPosition** node and wire its `ViewportUV` output into the texture sample's `UVs`.
- Wire the texture sample's `RGB` into **Emissive Color**.

`APortal` builds a dynamic instance of this material at runtime and feeds it the render target,
so the asset's default texture doesn't matter.

## 2. Level setup

- Give `PortalMesh` a flat plane mesh that faces the actor's **+X** axis (the red arrow). The
  whole mirroring/teleport math assumes the portal surface normal is the actor forward vector.
- Place two `APortal` actors. On each, set `LinkedPortal` to the other and assign `PortalMaterial`.
- Size `TeleportTrigger` to cover the doorway; it straddles the surface and detects crossings.

## Notes / possible extensions

- Single-bounce only: looking through portal A you won't see portal B's live surface
  (both planes are hidden from the capture to avoid feedback). Recursive portals need
  multiple captures rendered back-to-front.
- The render target uses a fixed `CaptureResolution` (longer axis) and follows the viewport aspect, so it is
  resolution-independent and works in portrait. Captures are skipped when the portal is off-screen
  (`WasRecentlyRendered`) or past `MaxCaptureDistance`, which is the main performance win.
- Teleports pawns and physics-simulating actors that cross front-to-back.
