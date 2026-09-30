# Confirmed product decisions

These decisions are frozen for the first Qiewer integration.

1. **Model3D is a standalone single-file viewer, like PDF.** 3D assets do not participate in normal F-thumbnail, Next/Previous, Compare or temporary-group navigation. Explicit opens launch/keep a dedicated Qiewer window. Preview-owned 2D image formats remain in the ordinary 2D browse chain.
2. **Do not eagerly load heavy formats while scanning/browsing.** Directory enumeration is extension-only. Model geometry is decoded only for the explicitly opened standalone model document. EXR/HDR/TGA/DDS decode remains deferred while 2D navigation is in a burst/fast state.
3. **One Advanced Preview button immediately to the right of Sequence.** It exists in the normal toolbar but is enabled only when the current file has a recognized advanced capability. The tooltip describes the current capability.
4. **PBR images remain ordinary 2D images by default.** A related texture set enables the Advanced Preview button; only clicking it generates a material preview.
5. **HDR/EXR are preview-only in the first integration.** No crop, color edit, redact, optimize or overwrite-save from the HDR path.
6. **TinyEXR remains isolated in Qiewer's existing Explorer-thumbnail path.** AdvancedPreview uses official OpenEXR. Do not merge the two codec ownerships during this PR.
7. **Advanced Preview has a dedicated mode toolbar.** Do not expose normal image editing tools while Model3D/HDR360/PBR mode is active.
8. **No animation/bones/model editing.** The scope is viewing only.
