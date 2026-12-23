#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <wincodec.h>
#include <wrl/client.h>

#include "CppUnitTest.h"

#include <FileClassifier.h>
#include <FolderDriveScanner.h>
#include <ImageLoader.h>
#include <PeekSettings.h>
#include <TextCodeLoader.h>
#include <ZipArchiveReader.h>
#include <MarkdownPreviewHandler/MarkdownParser.h>
#include <PdfHandlers/PdfRenderEngine.h>
#include <SvgHandlers/SvgRenderEngine.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stop_token>
#include <string>
#include <vector>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;
using Microsoft::WRL::ComPtr;

namespace
{
    std::filesystem::path MakeTempDir(const wchar_t* tag)
    {
        const auto dir = std::filesystem::temp_directory_path() / (std::wstring(L"PT_PeekTest_") + tag + L"_" + std::to_wstring(GetCurrentProcessId()));
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir, ec);
        return dir;
    }

    void AppendU16(std::vector<uint8_t>& buf, uint16_t v)
    {
        buf.push_back(static_cast<uint8_t>(v & 0xFF));
        buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    }

    void AppendU32(std::vector<uint8_t>& buf, uint32_t v)
    {
        buf.push_back(static_cast<uint8_t>(v & 0xFF));
        buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
        buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
        buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    }

    bool WriteStoredZip(const std::filesystem::path& path, const std::string& name, const std::string& content)
    {
        std::vector<uint8_t> buf;
        const uint32_t localOffset = 0;
        // Local file header
        AppendU32(buf, 0x04034b50u);
        AppendU16(buf, 20);
        AppendU16(buf, 0x0800u); // UTF-8
        AppendU16(buf, 0);       // store
        AppendU16(buf, 0);
        AppendU16(buf, 0);
        AppendU32(buf, 0);
        AppendU32(buf, static_cast<uint32_t>(content.size()));
        AppendU32(buf, static_cast<uint32_t>(content.size()));
        AppendU16(buf, static_cast<uint16_t>(name.size()));
        AppendU16(buf, 0);
        buf.insert(buf.end(), name.begin(), name.end());
        buf.insert(buf.end(), content.begin(), content.end());

        const uint32_t cdOffset = static_cast<uint32_t>(buf.size());
        // Central directory header
        AppendU32(buf, 0x02014b50u);
        AppendU16(buf, 20);
        AppendU16(buf, 20);
        AppendU16(buf, 0x0800u);
        AppendU16(buf, 0);
        AppendU16(buf, 0);
        AppendU16(buf, 0);
        AppendU32(buf, 0);
        AppendU32(buf, static_cast<uint32_t>(content.size()));
        AppendU32(buf, static_cast<uint32_t>(content.size()));
        AppendU16(buf, static_cast<uint16_t>(name.size()));
        AppendU16(buf, 0);
        AppendU16(buf, 0);
        AppendU16(buf, 0);
        AppendU16(buf, 0);
        AppendU32(buf, 0);
        AppendU32(buf, localOffset);
        buf.insert(buf.end(), name.begin(), name.end());

        const uint32_t cdSize = static_cast<uint32_t>(buf.size()) - cdOffset;
        // EOCD
        AppendU32(buf, 0x06054b50u);
        AppendU16(buf, 0);
        AppendU16(buf, 0);
        AppendU16(buf, 1);
        AppendU16(buf, 1);
        AppendU32(buf, cdSize);
        AppendU32(buf, cdOffset);
        AppendU16(buf, 0);

        std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
        ofs.write(reinterpret_cast<const char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
        return ofs.good();
    }

    bool WriteSolidImage(const std::filesystem::path& path, const GUID& container, uint32_t w, uint32_t h)
    {
        ComPtr<IWICImagingFactory> factory;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))) return false;
        ComPtr<IWICStream> stream;
        if (FAILED(factory->CreateStream(&stream))) return false;
        if (FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) return false;
        ComPtr<IWICBitmapEncoder> encoder;
        if (FAILED(factory->CreateEncoder(container, nullptr, &encoder))) return false;
        if (FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return false;
        ComPtr<IWICBitmapFrameEncode> frame;
        if (FAILED(encoder->CreateNewFrame(&frame, nullptr))) return false;
        if (FAILED(frame->Initialize(nullptr))) return false;
        if (FAILED(frame->SetSize(w, h))) return false;
        WICPixelFormatGUID pf = (container == GUID_ContainerFormatGif) ? GUID_WICPixelFormat8bppIndexed : GUID_WICPixelFormat32bppBGRA;
        if (FAILED(frame->SetPixelFormat(&pf))) return false;
        if (pf == GUID_WICPixelFormat8bppIndexed)
        {
            ComPtr<IWICPalette> pal;
            if (FAILED(factory->CreatePalette(&pal))) return false;
            WICColor colors[2] = { 0xFF000000u, 0xFF2040FFu };
            if (FAILED(pal->InitializeCustom(colors, 2))) return false;
            if (FAILED(frame->SetPalette(pal.Get()))) return false;
            std::vector<uint8_t> pixels(static_cast<size_t>(w) * h, 1u);
            if (FAILED(frame->WritePixels(h, w, static_cast<UINT>(pixels.size()), pixels.data()))) return false;
        }
        else
        {
            std::vector<uint8_t> pixels(static_cast<size_t>(w) * h * 4u, 0x80u);
            for (size_t i = 0; i < pixels.size(); i += 4)
            {
                pixels[i + 0] = 0xFF;
                pixels[i + 1] = 0x40;
                pixels[i + 2] = 0x20;
                pixels[i + 3] = 0xFF;
            }
            if (FAILED(frame->WritePixels(h, w * 4u, static_cast<UINT>(pixels.size()), pixels.data()))) return false;
        }
        if (FAILED(frame->Commit())) return false;
        return SUCCEEDED(encoder->Commit());
    }
}

namespace PeekUnitTests
{
    TEST_CLASS(PeekSettingsTests)
    {
    public:
        TEST_METHOD(DefaultsAndRoundTripPreservesUnknownKeys)
        {
            const std::wstring sample = LR"({
                "name": "Peek",
                "version": "0.0.1",
                "properties": {
                    "AlwaysOnTop": { "value": true },
                    "ConfirmFileDelete": false,
                    "EnableSpaceToActivate": true,
                    "CustomUnknown": "keep_me",
                    "ActivationShortcut": { "win": false, "ctrl": true, "alt": true, "shift": false, "code": 80 }
                }
            })";
            peek::PeekSettings parsed = peek::ParseSettingsJson(sample);
            Assert::IsTrue(parsed.alwaysOnTop);
            Assert::IsFalse(parsed.confirmFileDelete);
            Assert::IsTrue(parsed.activationShortcut.ctrl);
            Assert::IsTrue(parsed.activationShortcut.alt);
            Assert::AreEqual<uint32_t>(80u, parsed.activationShortcut.code);

            parsed.closeAfterLosingFocus = true;
            const std::wstring out = peek::SerializeSettingsJson(parsed);
            Assert::IsTrue(out.find(L"CustomUnknown") != std::wstring::npos);
            Assert::IsTrue(out.find(L"keep_me") != std::wstring::npos);
            Assert::IsTrue(out.find(L"EnableSpaceToActivate") != std::wstring::npos);

            const peek::PeekSettings reparsed = peek::ParseSettingsJson(out);
            Assert::IsTrue(reparsed == parsed);
        }
    };

    TEST_CLASS(FileClassifierTests)
    {
    public:
        TEST_METHOD(ClassifiesKnownExtensionsAndSniffsText)
        {
            Assert::AreEqual(static_cast<int>(peek::PeekKind::Image), static_cast<int>(peek::ClassifyByExtension(L"photo.PNG")));
            Assert::AreEqual(static_cast<int>(peek::PeekKind::Svg), static_cast<int>(peek::ClassifyByExtension(L"icon.svg")));
            Assert::AreEqual(static_cast<int>(peek::PeekKind::Pdf), static_cast<int>(peek::ClassifyByExtension(L"doc.pdf")));
            Assert::AreEqual(static_cast<int>(peek::PeekKind::Markdown), static_cast<int>(peek::ClassifyByExtension(L"README.md")));
            Assert::AreEqual(static_cast<int>(peek::PeekKind::MediaVideo), static_cast<int>(peek::ClassifyByExtension(L"clip.mp4")));
            Assert::AreEqual(static_cast<int>(peek::PeekKind::MediaAudio), static_cast<int>(peek::ClassifyByExtension(L"song.flac")));
            Assert::AreEqual(static_cast<int>(peek::PeekKind::Archive), static_cast<int>(peek::ClassifyByExtension(L"pkg.zip")));
            Assert::AreEqual(static_cast<int>(peek::PeekKind::Sqlite), static_cast<int>(peek::ClassifyByExtension(L"store.sqlite3")));
            Assert::AreEqual(static_cast<int>(peek::PeekKind::Drive), static_cast<int>(peek::ClassifyByExtension(L"C:\\")));
            Assert::AreEqual(static_cast<int>(peek::PeekKind::Folder), static_cast<int>(peek::ClassifyByExtension(L"C:\\Users", true)));

            const char textSample[] = "hello\nworld\t123";
            const char binSample[] = { 'M', 'Z', 0x00, 0x01, 0x02 };
            Assert::IsTrue(peek::LooksLikeTextContent(textSample, sizeof(textSample) - 1));
            Assert::IsFalse(peek::LooksLikeTextContent(binSample, sizeof(binSample)));
        }
    };

    TEST_CLASS(TextAndArchiveTests)
    {
    public:
        TEST_METHOD(LoadsUtf8CodeWithTokensAndZipEntries)
        {
            const auto dir = MakeTempDir(L"TextZip");
            const auto cppFile = dir / L"sample.cpp";
            {
                std::ofstream ofs(cppFile, std::ios::binary);
                ofs << "int main() {\n    // comment\n    return 42;\n}\n";
            }
            const peek::TextDocument doc = peek::LoadTextDocument(cppFile);
            Assert::IsTrue(doc.ok);
            Assert::AreEqual<size_t>(5, doc.lines.size());
            Assert::IsFalse(doc.lines[0].tokens.empty());
            Assert::AreEqual(static_cast<int>(peek::TokenKind::Keyword), static_cast<int>(doc.lines[0].tokens[0].kind));

            const auto zipFile = dir / L"test.zip";
            Assert::IsTrue(WriteStoredZip(zipFile, "hello/world.txt", "abc123"));
            const peek::ZipArchiveInfo zip = peek::ReadZipArchive(zipFile);
            Assert::IsTrue(zip.ok);
            Assert::AreEqual<size_t>(1, zip.entries.size());
            Assert::AreEqual<std::string>("hello/world.txt", zip.entries[0].nameUtf8);
            Assert::AreEqual<uint64_t>(6, zip.entries[0].uncompressedSize);

            std::error_code ec;
            std::filesystem::remove_all(dir, ec);
        }
    };

    TEST_CLASS(MediaAndEnginesTests)
    {
    public:
        TEST_METHOD(LoadsPngAndGifAndRendersSvgAndMarkdown)
        {
            const HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            const auto dir = MakeTempDir(L"ImgEng");

            const auto pngPath = dir / L"solid.png";
            Assert::IsTrue(WriteSolidImage(pngPath, GUID_ContainerFormatPng, 8, 6));
            const peek::LoadedImage png = peek::LoadImageRgba(pngPath);
            Assert::IsTrue(png.ok);
            Assert::AreEqual<uint32_t>(8, png.originalWidth);
            Assert::AreEqual<uint32_t>(6, png.originalHeight);
            Assert::AreEqual<size_t>(1, png.frames.size());

            const auto gifPath = dir / L"solid.gif";
            Assert::IsTrue(WriteSolidImage(gifPath, GUID_ContainerFormatGif, 8, 6));
            const peek::LoadedImage gif = peek::LoadImageRgba(gifPath);
            Assert::IsTrue(gif.ok);
            Assert::AreEqual<size_t>(1, gif.frames.size());

            const std::string svg = R"(<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32"><rect width="32" height="32" fill="#3366ff"/></svg>)";
            const std::span<const uint8_t> svgBytes(reinterpret_cast<const uint8_t*>(svg.data()), svg.size());
            const SvgRenderResult svgRes = RenderSvgToBgra(svgBytes, 64);
            Assert::IsTrue(svgRes.ok);
            Assert::IsTrue(svgRes.image.width > 0 && svgRes.image.height > 0);

            const MarkdownDocument md = ParseMarkdownUtf8("# Title\n\nHello **world**");
            Assert::IsTrue(md.blocks.size() >= 2);
            Assert::AreEqual(static_cast<int>(MarkdownBlockType::Heading), static_cast<int>(md.blocks[0].type));

            std::stop_source stop;
            const peek::FolderStats stats = peek::ScanFolderStats(dir, stop.get_token());
            Assert::IsTrue(stats.ok);
            Assert::AreEqual<uint64_t>(2, stats.fileCount);

            const peek::DriveSummary drive = peek::QueryDriveSummary(L"C:\\");
            Assert::IsTrue(drive.ok);
            Assert::IsTrue(drive.totalBytes > 0);

            // PdfRenderEngine smoke check: opening nonexistent file fails gracefully.
            pdf_handlers::PdfRenderEngine pdf;
            Assert::IsTrue(FAILED(pdf.Open(dir / L"missing.pdf")));
            Assert::IsFalse(pdf.IsOpen());

            std::error_code ec;
            std::filesystem::remove_all(dir, ec);
            if (SUCCEEDED(hrCo)) CoUninitialize();
        }
    };
}
