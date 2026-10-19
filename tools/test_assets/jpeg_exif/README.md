# Real JPEG regression fixture

`left01.jpg` is the unmodified calibration photograph from the pinned OpenCV
4.13.0 source distribution, `samples/data/left01.jpg`.

Upstream: https://github.com/opencv/opencv/blob/4.13.0/samples/data/left01.jpg
The upstream Apache License 2.0 and copyright notices are included as
`LICENSE-OpenCV.txt` and `COPYRIGHT-OpenCV.txt`.

`QiewerJpegExifBoundsTests` uses these real JPEG bytes as its default input and
adds adversarial EXIF APP1 records to project-local copies. The checked-in photo
is never modified. `QIEWER_JPEG_FIXTURE` can explicitly select another real input.
The default test has no dependency on a developer build directory, downloaded
JPEG source tree, or the Runner's optional OpenCV sample cache.
