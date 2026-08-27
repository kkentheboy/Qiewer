Qiewer Extended Raster Thumbnail Provider 1.11.0（维护工具）

正常安装/升级：
  Provider 随 Qiewer 安装器自动部署。
  不停止、不重启 Explorer；不自动删除 thumbcache。

格式策略：
  JPG/JPEG/JPE/JFIF：普通 RGB/HDR JPEG 直接委托 Windows Photo Thumbnail Provider；
                     只有检测到 4 通道 CMYK/YCCK 才走 Qiewer 的 ICC -> sRGB 修复。
  TIF/TIFF：普通 TIFF 直接委托 Windows Photo Thumbnail Provider；
            只有 PhotometricInterpretation=Separated/CMYK 才走 Qiewer 色彩管理链；优先直接读取 TIFF ICC tag 34675。
  EXR：Qiewer 接管。优先标准 preview，否则 TinyEXR 解码并映射到 SDR sRGB。
  TGA：Qiewer 接管，支持 8-bit 灰度、24/32-bit truecolor 和常见 RLE。
  PXR：Qiewer 接管，支持 Photoshop/Pixar dumped RGB PXR。
  IFF：Qiewer 接管，支持 Photoshop ILBM（含 24-plane RGB、ByteRun1）。
  EPS：Qiewer 接管 DOS EPS Binary 中内嵌的 TIFF preview；不引入 Ghostscript。
  SVG：Qiewer 接管，使用 Windows 原生 Direct2D SVG 解析/栅格化生成透明缩略图。

系统原生格式：
  PNG/BMP/GIF/ICO/JXR/DDS 等不由本 Provider 接管。
  JPEG/TIFF 虽然注册到本 Provider，但非 CMYK 文件会直接调用微软 Photo Thumbnail Provider，
  保持 Windows 原来的缩略图行为。

手工维护：
  install.bat    注册 Provider，不重启 Explorer。
  uninstall.bat  恢复安装前 Handler，不重启 Explorer。
  clear_thumbnail_cache.bat  仅在明确需要时清缓存；该操作才会重启 Explorer。
