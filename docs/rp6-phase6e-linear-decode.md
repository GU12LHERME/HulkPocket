# Phase 6E — fuse linear color conversion

The vendored GPU decoder's Texel format 0x12 is an exact four-byte BGRA copy; GuestTexture then swaps red/blue. For checked single-level linear A8R8G8B8 only, fuse the two passes using the existing NEON-capable SwapColorChannels, preserving alpha and excluding pitch padding. Validate shape, pitch, guest span and size cap before the fast path. Other formats and invalid layouts retain the reference decoder. Move the already decoded vector into the upload payload for single-level noncube textures rather than allocating and copying it again.

Regression compares padded 37x3 texture with varied bytes against DecodeGuestLevel plus scalar channel swap. Existing sampling, mip, palette, depth, and BC tests retained. Physical speedup not measured.
