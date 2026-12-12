# Font assets

`Montserrat-Medium.ttf` comes from the Montserrat font project by Julieta
Ulanovsky and is licensed under the SIL Open Font License 1.1.

The copy here was taken from `vendor/lvgl/scripts/generators/built_in_font/`
while VQGraphies still used LVGL. It is an asset of the VQE engine, not LVGL
code, and it must stay when the LVGL tree is deleted.

The engine rasterises it at runtime with `engine/vendor/stb_truetype.h`
(public domain / MIT, from the stb project).
