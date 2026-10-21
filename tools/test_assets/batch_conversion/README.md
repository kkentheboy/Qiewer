# Real batch conversion fixture

`basketball1.png` is the unmodified photograph from the pinned OpenCV 4.13.0
source distribution, `samples/data/basketball1.png`.

Upstream: https://github.com/opencv/opencv/blob/4.13.0/samples/data/basketball1.png

The Apache License 2.0 and copyright notices are included in the adjacent
`../jpeg_exif/LICENSE-OpenCV.txt` and `../jpeg_exif/COPYRIGHT-OpenCV.txt`.
The production batch conversion regression combines this real PNG with the
existing `../jpeg_exif/left01.jpg` photograph; only project-local copies are
converted. No optional dependency sample cache is required.
