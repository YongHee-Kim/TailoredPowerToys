#include "pch.h"
#include "WicResizeEngine.h"
#include "ResizeMath.h"

#include <propvarutil.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <wincodec.h>
#include <wincodecsdk.h>
#include <wrl/client.h>

#include <algorithm>
#include <filesystem>
#include <format>
#include <vector>

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "propsys.lib")
#pragma comment(lib, "shell32.lib")

namespace imageresizer
{
    namespace
    {
        using Microsoft::WRL::ComPtr;

        std::wstring HrMessage(HRESULT hr, const wchar_t* step)
        {
            return std::format(L"{} failed (0x{:08X})", step, static_cast<unsigned int>(hr));
        }

        std::wstring ToLower(std::wstring_view s)
        {
            std::wstring out(s);
            for (wchar_t& ch : out)
            {
                ch = static_cast<wchar_t>(towlower(ch));
            }
            return out;
        }

        bool ParseGuidNoBraces(std::wstring_view text, GUID& out)
        {
            std::wstring braced;
            if (!text.empty() && text.front() == L'{')
            {
                braced = std::wstring(text);
            }
            else
            {
                braced = L"{" + std::wstring(text) + L"}";
            }
            return SUCCEEDED(CLSIDFromString(braced.c_str(), &out));
        }

        GUID ContainerToEncoderGuid(const GUID& container, const std::wstring& fallbackGuidStr)
        {
            if (container == GUID_ContainerFormatBmp) return GUID_ContainerFormatBmp;
            if (container == GUID_ContainerFormatPng) return GUID_ContainerFormatPng;
            if (container == GUID_ContainerFormatJpeg) return GUID_ContainerFormatJpeg;
            if (container == GUID_ContainerFormatGif) return GUID_ContainerFormatGif;
            if (container == GUID_ContainerFormatTiff) return GUID_ContainerFormatTiff;
            if (container == GUID_ContainerFormatWmp) return GUID_ContainerFormatWmp;

            GUID parsed{};
            if (ParseGuidNoBraces(fallbackGuidStr, parsed))
            {
                return parsed;
            }
            return GUID_ContainerFormatJpeg;
        }

        std::wstring DefaultExtensionForContainer(const GUID& container)
        {
            if (container == GUID_ContainerFormatPng) return L".png";
            if (container == GUID_ContainerFormatBmp) return L".bmp";
            if (container == GUID_ContainerFormatGif) return L".gif";
            if (container == GUID_ContainerFormatTiff) return L".tif";
            if (container == GUID_ContainerFormatWmp) return L".jxr";
            return L".jpg";
        }

        bool IsExtensionCompatibleWithContainer(const std::wstring& extLower, const GUID& container)
        {
            if (container == GUID_ContainerFormatPng) return extLower == L".png";
            if (container == GUID_ContainerFormatBmp) return extLower == L".bmp" || extLower == L".dib" || extLower == L".rle";
            if (container == GUID_ContainerFormatGif) return extLower == L".gif";
            if (container == GUID_ContainerFormatTiff) return extLower == L".tif" || extLower == L".tiff";
            if (container == GUID_ContainerFormatWmp) return extLower == L".jxr" || extLower == L".wdp" || extLower == L".hdp";
            return extLower == L".jpg" || extLower == L".jpeg" || extLower == L".jpe" || extLower == L".jfif";
        }

        WICBitmapTransformOptions OrientationToTransform(uint16_t orientation) noexcept
        {
            switch (orientation)
            {
            case 2: return WICBitmapTransformFlipHorizontal;
            case 3: return WICBitmapTransformRotate180;
            case 4: return WICBitmapTransformFlipVertical;
            case 5: return static_cast<WICBitmapTransformOptions>(WICBitmapTransformRotate90 | WICBitmapTransformFlipHorizontal);
            case 6: return WICBitmapTransformRotate90;
            case 7: return static_cast<WICBitmapTransformOptions>(WICBitmapTransformRotate270 | WICBitmapTransformFlipHorizontal);
            case 8: return WICBitmapTransformRotate270;
            default: return WICBitmapTransformRotate0;
            }
        }

        uint16_t ReadExifOrientation(IWICBitmapFrameDecode* frame)
        {
            ComPtr<IWICMetadataQueryReader> reader;
            if (FAILED(frame->GetMetadataQueryReader(&reader)) || !reader)
            {
                return 1;
            }
            PROPVARIANT value{};
            PropVariantInit(&value);
            uint16_t orientation = 1;
            if (SUCCEEDED(reader->GetMetadataByName(L"/app1/ifd/{ushort=274}", &value)))
            {
                if (value.vt == VT_UI2)
                {
                    orientation = value.uiVal;
                }
            }
            PropVariantClear(&value);
            return orientation;
        }

        void ResetOrientationMetadata(IWICMetadataQueryWriter* writer)
        {
            if (!writer) return;
            PROPVARIANT val{};
            PropVariantInit(&val);
            val.vt = VT_UI2;
            val.uiVal = 1;
            writer->SetMetadataByName(L"/app1/ifd/{ushort=274}", &val);
            PropVariantClear(&val);
        }

        void ApplyEncoderOptions(IPropertyBag2* bag, const GUID& container, const ImageResizerSettings& settings)
        {
            if (!bag)
            {
                return;
            }
            auto writeFloat = [bag](LPCOLESTR name, float value) {
                std::wstring nameCopy(name);
                PROPBAG2 opt{};
                opt.pstrName = nameCopy.data();
                VARIANT v{};
                VariantInit(&v);
                v.vt = VT_R4;
                v.fltVal = value;
                bag->Write(1, &opt, &v);
            };
            auto writeBool = [bag](LPCOLESTR name, bool value) {
                std::wstring nameCopy(name);
                PROPBAG2 opt{};
                opt.pstrName = nameCopy.data();
                VARIANT v{};
                VariantInit(&v);
                v.vt = VT_BOOL;
                v.boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
                bag->Write(1, &opt, &v);
            };
            auto writeByte = [bag](LPCOLESTR name, BYTE value) {
                std::wstring nameCopy(name);
                PROPBAG2 opt{};
                opt.pstrName = nameCopy.data();
                VARIANT v{};
                VariantInit(&v);
                v.vt = VT_UI1;
                v.bVal = value;
                bag->Write(1, &opt, &v);
            };

            if (container == GUID_ContainerFormatJpeg || container == GUID_ContainerFormatWmp)
            {
                const float q = static_cast<float>(std::clamp(settings.jpegQualityLevel, 1, 100)) / 100.0f;
                writeFloat(L"ImageQuality", q);
            }
            else if (container == GUID_ContainerFormatPng)
            {
                if (settings.pngInterlaceOption == PngInterlaceOption::On)
                    writeBool(L"InterlaceOption", true);
                else if (settings.pngInterlaceOption == PngInterlaceOption::Off)
                    writeBool(L"InterlaceOption", false);
            }
            else if (container == GUID_ContainerFormatTiff)
            {
                switch (settings.tiffCompressOption)
                {
                case TiffCompressOption::None: writeByte(L"TiffCompressionMethod", WICTiffCompressionNone); break;
                case TiffCompressOption::Ccitt3: writeByte(L"TiffCompressionMethod", WICTiffCompressionCCITT3); break;
                case TiffCompressOption::Ccitt4: writeByte(L"TiffCompressionMethod", WICTiffCompressionCCITT4); break;
                case TiffCompressOption::Lzw: writeByte(L"TiffCompressionMethod", WICTiffCompressionLZW); break;
                case TiffCompressOption::Rle: writeByte(L"TiffCompressionMethod", WICTiffCompressionRLE); break;
                case TiffCompressOption::Zip: writeByte(L"TiffCompressionMethod", WICTiffCompressionZIP); break;
                case TiffCompressOption::Default:
                default: break;
                }
            }
        }

        void CopyColorContexts(IWICImagingFactory* factory, IWICBitmapFrameDecode* src, IWICBitmapFrameEncode* dst)
        {
            UINT count = 0;
            if (FAILED(src->GetColorContexts(0, nullptr, &count)) || count == 0)
            {
                return;
            }
            std::vector<ComPtr<IWICColorContext>> holders(count);
            std::vector<IWICColorContext*> raw(count, nullptr);
            for (UINT i = 0; i < count; ++i)
            {
                if (FAILED(factory->CreateColorContext(&holders[i])))
                {
                    return;
                }
                raw[i] = holders[i].Get();
            }
            if (SUCCEEDED(src->GetColorContexts(count, raw.data(), &count)) && count > 0)
            {
                dst->SetColorContexts(count, raw.data());
            }
        }

        void CopyMetadataBlocks(IWICBitmapFrameDecode* src, IWICBitmapFrameEncode* dst, bool resetOrientation)
        {
            ComPtr<IWICMetadataBlockReader> reader;
            ComPtr<IWICMetadataBlockWriter> writer;
            if (SUCCEEDED(src->QueryInterface(IID_PPV_ARGS(&reader))) &&
                SUCCEEDED(dst->QueryInterface(IID_PPV_ARGS(&writer))))
            {
                writer->InitializeFromBlockReader(reader.Get());
            }
            if (resetOrientation)
            {
                ComPtr<IWICMetadataQueryWriter> qw;
                if (SUCCEEDED(dst->GetMetadataQueryWriter(&qw)) && qw)
                {
                    ResetOrientationMetadata(qw.Get());
                }
            }
        }

        bool SendToRecycleBin(const std::wstring& path)
        {
            std::wstring doubleNull(path);
            doubleNull.push_back(L'\0');
            doubleNull.push_back(L'\0');
            SHFILEOPSTRUCTW op{};
            op.wFunc = FO_DELETE;
            op.pFrom = doubleNull.c_str();
            op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
            return SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted;
        }

        bool GetOriginalWriteTime(const std::wstring& path, FILETIME& outWriteTime)
        {
            HANDLE h = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h == INVALID_HANDLE_VALUE)
            {
                return false;
            }
            const BOOL ok = GetFileTime(h, nullptr, nullptr, &outWriteTime);
            CloseHandle(h);
            return ok != FALSE;
        }

        bool SetFileWriteTime(const std::wstring& path, const FILETIME& writeTime)
        {
            HANDLE h = CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h == INVALID_HANDLE_VALUE)
            {
                return false;
            }
            const BOOL ok = SetFileTime(h, nullptr, nullptr, &writeTime);
            CloseHandle(h);
            return ok != FALSE;
        }
    }

    ResizeFileResult ResizeImageFile(
        const std::wstring& inputPath,
        const std::wstring& destinationDirectory,
        const ImageResizerSettings& settings)
    {
        ResizeFileResult result;
        result.inputPath = inputPath;

        FILETIME origWriteTime{};
        const bool haveWriteTime = settings.keepDateModified && GetOriginalWriteTime(inputPath, origWriteTime);

        ComPtr<IWICImagingFactory> factory;
        HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory2, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
        if (FAILED(hr))
        {
            hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
        }
        if (FAILED(hr))
        {
            result.errorMessage = HrMessage(hr, L"Create WIC factory");
            return result;
        }

        ComPtr<IWICBitmapDecoder> decoder;
        hr = factory->CreateDecoderFromFilename(inputPath.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder);
        if (FAILED(hr))
        {
            result.errorMessage = HrMessage(hr, L"Decode image");
            return result;
        }

        GUID srcContainer{};
        decoder->GetContainerFormat(&srcContainer);
        const GUID encoderContainer = ContainerToEncoderGuid(srcContainer, settings.fallbackEncoder);

        UINT frameCount = 0;
        hr = decoder->GetFrameCount(&frameCount);
        if (FAILED(hr) || frameCount == 0)
        {
            result.errorMessage = L"Image has no readable frames.";
            return result;
        }

        ComPtr<IWICBitmapFrameDecode> firstFrame;
        hr = decoder->GetFrame(0, &firstFrame);
        if (FAILED(hr))
        {
            result.errorMessage = HrMessage(hr, L"Read frame 0");
            return result;
        }

        UINT rawW = 0, rawH = 0;
        firstFrame->GetSize(&rawW, &rawH);
        double dpiX = 96.0, dpiY = 96.0;
        firstFrame->GetResolution(&dpiX, &dpiY);

        const uint16_t exifOrientation = ReadExifOrientation(firstFrame.Get());
        const bool swapOrientation = !settings.removeMetadata ? false : (exifOrientation == 5 || exifOrientation == 6 || exifOrientation == 7 || exifOrientation == 8);
        const UINT effectiveW = swapOrientation ? rawH : rawW;
        const UINT effectiveH = swapOrientation ? rawW : rawH;

        const ResizeSize& target = settings.ActiveSize();
        const ResizeDimensions dims = CalculateResizeDimensions(
            effectiveW, effectiveH, dpiX, dpiY, target, settings.ignoreOrientation, settings.shrinkOnly);

        const std::filesystem::path inFsPath(inputPath);
        const std::wstring destDir = destinationDirectory.empty() ? inFsPath.parent_path().wstring() : destinationDirectory;
        std::wstring ext = inFsPath.extension().wstring();
        if (!IsExtensionCompatibleWithContainer(ToLower(ext), encoderContainer))
        {
            ext = DefaultExtensionForContainer(encoderContainer);
        }

        std::error_code ec;
        std::filesystem::create_directories(destDir, ec);

        std::wstring finalPath;
        std::wstring writePath;
        bool replacing = settings.replace && destinationDirectory.empty();
        if (replacing)
        {
            finalPath = (std::filesystem::path(destDir) / (inFsPath.stem().wstring() + ext)).wstring();
            writePath = finalPath + L".ir_tmp_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetTickCount64()) + ext;
        }
        else
        {
            const std::wstring stem = FormatOutputFileStem(
                settings.fileNameFormat,
                inFsPath.stem().wstring(),
                settings.ResolveDisplayName(target),
                target.width,
                target.showHeight ? target.height : 0.0,
                dims.OutputWidth(),
                dims.OutputHeight());
            finalPath = BuildUniqueDestinationPath(destDir, stem, ext, [](const std::wstring& p) {
                std::error_code existsEc;
                return std::filesystem::exists(p, existsEc);
            });
            writePath = finalPath;
        }

        // Write encoded output inside a scope so file handles close before replace/timestamp.
        {
            ComPtr<IWICStream> outStream;
            hr = factory->CreateStream(&outStream);
            if (SUCCEEDED(hr))
            {
                hr = outStream->InitializeFromFilename(writePath.c_str(), GENERIC_WRITE);
            }
            if (FAILED(hr))
            {
                result.errorMessage = HrMessage(hr, L"Open output file");
                return result;
            }

            ComPtr<IWICBitmapEncoder> encoder;
            hr = factory->CreateEncoder(encoderContainer, nullptr, &encoder);
            if (FAILED(hr))
            {
                result.errorMessage = HrMessage(hr, L"Create encoder");
                return result;
            }

            hr = encoder->Initialize(outStream.Get(), WICBitmapEncoderNoCache);
            if (FAILED(hr))
            {
                result.errorMessage = HrMessage(hr, L"Initialize encoder");
                return result;
            }

            // Copy global container metadata (e.g. GIF logical screen/loop) when keeping metadata.
            if (!settings.removeMetadata && frameCount > 1)
            {
                ComPtr<IWICMetadataQueryReader> decMeta;
                ComPtr<IWICMetadataQueryWriter> encMeta;
                if (SUCCEEDED(decoder->GetMetadataQueryReader(&decMeta)) &&
                    SUCCEEDED(encoder->GetMetadataQueryWriter(&encMeta)))
                {
                    PROPVARIANT pv{};
                    PropVariantInit(&pv);
                    if (SUCCEEDED(decMeta->GetMetadataByName(L"/appext/data", &pv)))
                    {
                        encMeta->SetMetadataByName(L"/appext/data", &pv);
                    }
                    PropVariantClear(&pv);
                }
            }

            for (UINT fi = 0; fi < frameCount; ++fi)
            {
                ComPtr<IWICBitmapFrameDecode> srcFrame;
                hr = decoder->GetFrame(fi, &srcFrame);
                if (FAILED(hr))
                {
                    result.errorMessage = HrMessage(hr, L"Read frame");
                    outStream.Reset();
                    DeleteFileW(writePath.c_str());
                    return result;
                }

                ComPtr<IWICBitmapFrameEncode> dstFrame;
                ComPtr<IPropertyBag2> props;
                hr = encoder->CreateNewFrame(&dstFrame, &props);
                if (FAILED(hr))
                {
                    result.errorMessage = HrMessage(hr, L"Create encoder frame");
                    outStream.Reset();
                    DeleteFileW(writePath.c_str());
                    return result;
                }

                ApplyEncoderOptions(props.Get(), encoderContainer, settings);
                hr = dstFrame->Initialize(props.Get());
                if (FAILED(hr))
                {
                    result.errorMessage = HrMessage(hr, L"Initialize encoder frame");
                    outStream.Reset();
                    DeleteFileW(writePath.c_str());
                    return result;
                }

                ComPtr<IWICBitmapSource> current = srcFrame;
                auto ensureScalableFormat = [&factory, &current]() -> HRESULT {
                    WICPixelFormatGUID pf{};
                    if (FAILED(current->GetPixelFormat(&pf)))
                    {
                        return S_OK;
                    }
                    if (pf == GUID_WICPixelFormat1bppIndexed ||
                        pf == GUID_WICPixelFormat2bppIndexed ||
                        pf == GUID_WICPixelFormat4bppIndexed ||
                        pf == GUID_WICPixelFormat8bppIndexed ||
                        pf == GUID_WICPixelFormatBlackWhite ||
                        pf == GUID_WICPixelFormat2bppGray ||
                        pf == GUID_WICPixelFormat4bppGray)
                    {
                        ComPtr<IWICFormatConverter> converter;
                        HRESULT cvtHr = factory->CreateFormatConverter(&converter);
                        if (SUCCEEDED(cvtHr))
                        {
                            cvtHr = converter->Initialize(current.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
                        }
                        if (SUCCEEDED(cvtHr))
                        {
                            current = converter;
                        }
                        return cvtHr;
                    }
                    return S_OK;
                };

                bool didBakeOrientation = false;
                if (settings.removeMetadata && exifOrientation != 1)
                {
                    ComPtr<IWICBitmapFlipRotator> rotator;
                    if (SUCCEEDED(factory->CreateBitmapFlipRotator(&rotator)) &&
                        SUCCEEDED(rotator->Initialize(current.Get(), OrientationToTransform(exifOrientation))))
                    {
                        current = rotator;
                        didBakeOrientation = true;
                    }
                }

                if (!dims.noTransformNeeded && dims.scaledWidth > 0 && dims.scaledHeight > 0)
                {
                    ensureScalableFormat();
                    ComPtr<IWICBitmapScaler> scaler;
                    hr = factory->CreateBitmapScaler(&scaler);
                    if (SUCCEEDED(hr))
                    {
                        hr = scaler->Initialize(current.Get(), dims.scaledWidth, dims.scaledHeight, WICBitmapInterpolationModeHighQualityCubic);
                    }
                    if (hr == WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT)
                    {
                        ComPtr<IWICFormatConverter> converter;
                        if (SUCCEEDED(factory->CreateFormatConverter(&converter)) &&
                            SUCCEEDED(converter->Initialize(current.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
                        {
                            current = converter;
                            scaler.Reset();
                            hr = factory->CreateBitmapScaler(&scaler);
                            if (SUCCEEDED(hr))
                            {
                                hr = scaler->Initialize(current.Get(), dims.scaledWidth, dims.scaledHeight, WICBitmapInterpolationModeHighQualityCubic);
                            }
                        }
                    }
                    if (FAILED(hr))
                    {
                        scaler.Reset();
                        hr = factory->CreateBitmapScaler(&scaler);
                        if (SUCCEEDED(hr))
                        {
                            hr = scaler->Initialize(current.Get(), dims.scaledWidth, dims.scaledHeight, WICBitmapInterpolationModeFant);
                        }
                    }
                    if (SUCCEEDED(hr))
                    {
                        current = scaler;
                    }

                    if (dims.crop)
                    {
                        ComPtr<IWICBitmapClipper> clipper;
                        WICRect rc{
                            static_cast<INT>(dims.crop->x),
                            static_cast<INT>(dims.crop->y),
                            static_cast<INT>(dims.crop->width),
                            static_cast<INT>(dims.crop->height)
                        };
                        if (SUCCEEDED(factory->CreateBitmapClipper(&clipper)) &&
                            SUCCEEDED(clipper->Initialize(current.Get(), &rc)))
                        {
                            current = clipper;
                        }
                    }
                }

                dstFrame->SetSize(dims.OutputWidth(), dims.OutputHeight());
                dstFrame->SetResolution(dpiX > 0.0 ? dpiX : 96.0, dpiY > 0.0 ? dpiY : 96.0);

                if (!settings.removeMetadata)
                {
                    CopyColorContexts(factory.Get(), srcFrame.Get(), dstFrame.Get());
                    CopyMetadataBlocks(srcFrame.Get(), dstFrame.Get(), didBakeOrientation);
                }
                else
                {
                    CopyColorContexts(factory.Get(), srcFrame.Get(), dstFrame.Get());
                }

                hr = dstFrame->WriteSource(current.Get(), nullptr);
                if (hr == WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT && encoderContainer == GUID_ContainerFormatGif)
                {
                    ComPtr<IWICPalette> palette;
                    ComPtr<IWICFormatConverter> converter;
                    if (SUCCEEDED(factory->CreatePalette(&palette)) &&
                        SUCCEEDED(palette->InitializeFromBitmap(current.Get(), 256, TRUE)) &&
                        SUCCEEDED(factory->CreateFormatConverter(&converter)) &&
                        SUCCEEDED(converter->Initialize(current.Get(), GUID_WICPixelFormat8bppIndexed, WICBitmapDitherTypeErrorDiffusion, palette.Get(), 0.0, WICBitmapPaletteTypeMedianCut)))
                    {
                        hr = dstFrame->WriteSource(converter.Get(), nullptr);
                    }
                }
                if (FAILED(hr))
                {
                    result.errorMessage = HrMessage(hr, L"Write frame pixels");
                    outStream.Reset();
                    DeleteFileW(writePath.c_str());
                    return result;
                }

                hr = dstFrame->Commit();
                if (FAILED(hr))
                {
                    result.errorMessage = HrMessage(hr, L"Commit frame");
                    outStream.Reset();
                    DeleteFileW(writePath.c_str());
                    return result;
                }
            }

            hr = encoder->Commit();
            if (FAILED(hr))
            {
                result.errorMessage = HrMessage(hr, L"Commit image");
                outStream.Reset();
                DeleteFileW(writePath.c_str());
                return result;
            }
        }

        // Release decoder before attempting to recycle/replace the input file.
        firstFrame.Reset();
        decoder.Reset();

        if (replacing)
        {
            const std::wstring backupPath = inputPath + L".ir_bak_" + std::to_wstring(GetCurrentProcessId());
            if (!MoveFileExW(inputPath.c_str(), backupPath.c_str(), MOVEFILE_REPLACE_EXISTING))
            {
                DeleteFileW(writePath.c_str());
                result.errorMessage = L"Could not replace original file (it may be locked).";
                return result;
            }
            if (!MoveFileExW(writePath.c_str(), finalPath.c_str(), MOVEFILE_REPLACE_EXISTING))
            {
                MoveFileExW(backupPath.c_str(), inputPath.c_str(), MOVEFILE_REPLACE_EXISTING);
                DeleteFileW(writePath.c_str());
                result.errorMessage = L"Failed moving resized image into place.";
                return result;
            }
            // Send the backup (original) to the Recycle Bin; fall back to DeleteFileW only if Recycle Bin refuses.
            if (!SendToRecycleBin(backupPath))
            {
                DeleteFileW(backupPath.c_str());
            }
        }

        if (haveWriteTime)
        {
            SetFileWriteTime(finalPath, origWriteTime);
        }

        result.outputPath = finalPath;
        result.succeeded = true;
        return result;
    }

    std::vector<ResizeFileResult> ResizeImageBatch(
        const std::vector<std::wstring>& inputPaths,
        const std::wstring& destinationDirectory,
        const ImageResizerSettings& settings,
        std::atomic<bool>& cancelFlag,
        const std::function<void(size_t completed, size_t total, const std::wstring& currentPath)>& onProgress)
    {
        std::vector<ResizeFileResult> results;
        results.reserve(inputPaths.size());
        const size_t total = inputPaths.size();
        for (size_t i = 0; i < total; ++i)
        {
            if (cancelFlag.load(std::memory_order_acquire))
            {
                break;
            }
            if (onProgress)
            {
                onProgress(i, total, inputPaths[i]);
            }
            results.push_back(ResizeImageFile(inputPaths[i], destinationDirectory, settings));
        }
        if (onProgress && !cancelFlag.load(std::memory_order_acquire))
        {
            onProgress(total, total, L"");
        }
        return results;
    }
}
