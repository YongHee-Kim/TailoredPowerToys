#include "pch.h"

#include "BmpWriter.h"
#include "PdfRenderEngine.h"

#include <objbase.h>
#include <wil/resource.h>

#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <vector>

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace
{
    struct TempDirGuard
    {
        std::filesystem::path path;

        explicit TempDirGuard(const wchar_t* prefix)
        {
            GUID guid{};
            Assert::IsTrue(SUCCEEDED(CoCreateGuid(&guid)));
            wchar_t guidBuf[64]{};
            Assert::IsTrue(StringFromGUID2(guid, guidBuf, static_cast<int>(std::size(guidBuf))) > 0);
            path = std::filesystem::temp_directory_path() / (std::wstring(prefix) + guidBuf);
            std::filesystem::create_directories(path);
        }

        ~TempDirGuard()
        {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }

        TempDirGuard(const TempDirGuard&) = delete;
        TempDirGuard& operator=(const TempDirGuard&) = delete;
    };

    // Generates a valid minimal ISO 32000-1 PDF:
    // 1 page, MediaBox [0 0 200 100], filled solid red ("1 0 0 rg 0 0 200 100 re f").
    std::string BuildMinimalRedPdf()
    {
        const std::string content = "1 0 0 rg 0 0 200 100 re f\n";
        std::string pdf = "%PDF-1.4\n";

        std::vector<size_t> offsets;
        offsets.push_back(0); // object 0 (free)

        offsets.push_back(pdf.size());
        pdf += "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n";

        offsets.push_back(pdf.size());
        pdf += "2 0 obj\n<< /Type /Pages /Kids [3 0 R] /Count 1 >>\nendobj\n";

        offsets.push_back(pdf.size());
        pdf += "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 100] /Contents 4 0 R >>\nendobj\n";

        offsets.push_back(pdf.size());
        pdf += std::format("4 0 obj\n<< /Length {} >>\nstream\n{}endstream\nendobj\n", content.size(), content);

        const size_t xrefOffset = pdf.size();
        pdf += std::format("xref\n0 {}\n", offsets.size());
        pdf += "0000000000 65535 f \n";
        for (size_t i = 1; i < offsets.size(); ++i)
        {
            pdf += std::format("{:010} 00000 n \n", offsets[i]);
        }

        pdf += std::format("trailer\n<< /Size {} /Root 1 0 R >>\nstartxref\n{}\n%%EOF\n", offsets.size(), xrefOffset);
        return pdf;
    }

    void WriteBinaryFile(const std::filesystem::path& path, const std::string& data)
    {
        std::ofstream out(path, std::ios::binary | std::ios::out | std::ios::trunc);
        Assert::IsTrue(out.is_open());
        if (!data.empty())
        {
            out.write(data.data(), static_cast<std::streamsize>(data.size()));
        }
        out.close();
        Assert::IsTrue(out.good());
    }
}

namespace PdfHandlersUnitTests
{
    TEST_CLASS(PdfHandlersTests)
    {
    public:
        TEST_METHOD(RenderValidPdfAndVerifyRedPixel)
        {
            pdf_handlers::MtaApartmentScope apartment;
            TempDirGuard tempDir(L"PdfRenderTest_");
            const auto pdfPath = tempDir.path / L"red.pdf";
            WriteBinaryFile(pdfPath, BuildMinimalRedPdf());

            pdf_handlers::PdfRenderEngine engine;
            const HRESULT openHr = engine.Open(pdfPath);
            Assert::IsTrue(SUCCEEDED(openHr), L"Expected valid minimal PDF to open successfully.");
            Assert::AreEqual(1u, engine.Info().pageCount);

            const auto& pageSize = engine.Info().pageSizes[0];
            const auto fitted = pdf_handlers::ComputeFittedSize(pageSize.width, pageSize.height, 128);
            Assert::AreEqual(128u, fitted.width);
            Assert::AreEqual(64u, fitted.height);

            std::vector<uint8_t> pixels;
            uint32_t stride = 0;
            uint32_t outW = 0;
            uint32_t outH = 0;
            const HRESULT renderHr = engine.RenderPageToBgra(0, fitted.width, fitted.height, pixels, stride, outW, outH);
            Assert::IsTrue(SUCCEEDED(renderHr), L"Expected page 0 render to succeed.");
            Assert::AreEqual(128u, outW);
            Assert::AreEqual(64u, outH);
            Assert::AreEqual(128u * 4u, stride);

            const size_t centerOffset = static_cast<size_t>(outH / 2) * stride + static_cast<size_t>(outW / 2) * 4u;
            const uint8_t b = pixels[centerOffset + 0];
            const uint8_t g = pixels[centerOffset + 1];
            const uint8_t r = pixels[centerOffset + 2];
            const uint8_t a = pixels[centerOffset + 3];

            Assert::IsTrue(r > 200, L"Center pixel R should be > 200.");
            Assert::IsTrue(g < 50, L"Center pixel G should be < 50.");
            Assert::IsTrue(b < 50, L"Center pixel B should be < 50.");
            Assert::AreEqual(static_cast<uint8_t>(255), a);
        }

        TEST_METHOD(WriteBmp32AndLoadImageRoundTrip)
        {
            pdf_handlers::MtaApartmentScope apartment;
            TempDirGuard tempDir(L"PdfBmpTest_");
            const auto pdfPath = tempDir.path / L"red.pdf";
            const auto bmpPath = tempDir.path / L"red.bmp";
            WriteBinaryFile(pdfPath, BuildMinimalRedPdf());

            pdf_handlers::PdfRenderEngine engine;
            Assert::IsTrue(SUCCEEDED(engine.Open(pdfPath)));

            std::vector<uint8_t> pixels;
            uint32_t stride = 0;
            uint32_t outW = 0;
            uint32_t outH = 0;
            Assert::IsTrue(SUCCEEDED(engine.RenderPageToBgra(0, 128, 64, pixels, stride, outW, outH)));
            Assert::IsTrue(pdf_handlers::WriteBmp32(bmpPath, outW, outH, pixels.data(), stride));

            // Verify classic 40-byte BITMAPINFOHEADER and bottom-up BI_RGB layout on disk.
            {
                std::ifstream in(bmpPath, std::ios::binary);
                Assert::IsTrue(in.is_open());
                BITMAPFILEHEADER bfh{};
                BITMAPINFOHEADER bih{};
                in.read(reinterpret_cast<char*>(&bfh), sizeof(bfh));
                in.read(reinterpret_cast<char*>(&bih), sizeof(bih));
                Assert::IsTrue(in.good());
                Assert::AreEqual(static_cast<WORD>(0x4D42), bfh.bfType);
                Assert::AreEqual(static_cast<DWORD>(sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER)), bfh.bfOffBits);
                Assert::AreEqual(static_cast<DWORD>(40), bih.biSize);
                Assert::AreEqual(static_cast<LONG>(128), bih.biWidth);
                Assert::AreEqual(static_cast<LONG>(64), bih.biHeight);
                Assert::AreEqual(static_cast<WORD>(32), bih.biBitCount);
                Assert::AreEqual(static_cast<DWORD>(BI_RGB), bih.biCompression);
                Assert::AreEqual(static_cast<DWORD>(128u * 64u * 4u), bih.biSizeImage);
            }

            wil::unique_hbitmap hbmp(static_cast<HBITMAP>(
                LoadImageW(nullptr, bmpPath.c_str(), IMAGE_BITMAP, 0, 0, LR_LOADFROMFILE | LR_CREATEDIBSECTION)));
            Assert::IsTrue(hbmp.is_valid(), L"LoadImageW with LR_CREATEDIBSECTION should succeed.");

            DIBSECTION ds{};
            Assert::AreEqual(static_cast<int>(sizeof(DIBSECTION)), GetObjectW(hbmp.get(), sizeof(DIBSECTION), &ds));
            Assert::AreEqual(static_cast<LONG>(128), ds.dsBm.bmWidth);
            Assert::AreEqual(static_cast<LONG>(64), ds.dsBm.bmHeight);
            Assert::AreEqual(static_cast<WORD>(32), ds.dsBm.bmBitsPixel);
            Assert::IsNotNull(ds.dsBm.bmBits);

            const auto* bits = static_cast<const uint8_t*>(ds.dsBm.bmBits);
            const size_t pitch = static_cast<size_t>(ds.dsBm.bmWidthBytes);
            const size_t centerOffset = 32u * pitch + 64u * 4u;
            Assert::IsTrue(bits[centerOffset + 2] > 200, L"BMP center pixel R should be > 200.");
            Assert::IsTrue(bits[centerOffset + 1] < 50, L"BMP center pixel G should be < 50.");
            Assert::IsTrue(bits[centerOffset + 0] < 50, L"BMP center pixel B should be < 50.");
            Assert::AreEqual(static_cast<uint8_t>(255), bits[centerOffset + 3]);
        }

        TEST_METHOD(OpenCorruptEmptyMissingPdfFailsCleanly)
        {
            pdf_handlers::MtaApartmentScope apartment;
            TempDirGuard tempDir(L"PdfInvalidTest_");

            pdf_handlers::PdfRenderEngine engine;

            // Missing file
            const auto missingPath = tempDir.path / L"does_not_exist.pdf";
            Assert::IsTrue(FAILED(engine.Open(missingPath)));
            Assert::IsFalse(engine.IsOpen());

            // Empty file
            const auto emptyPath = tempDir.path / L"empty.pdf";
            WriteBinaryFile(emptyPath, "");
            Assert::IsTrue(FAILED(engine.Open(emptyPath)));
            Assert::IsFalse(engine.IsOpen());

            // Corrupt file
            const auto corruptPath = tempDir.path / L"corrupt.pdf";
            WriteBinaryFile(corruptPath, "not a pdf at all! %PDF-broken 0xDEADBEEF");
            Assert::IsTrue(FAILED(engine.Open(corruptPath)));
            Assert::IsFalse(engine.IsOpen());

            // Out-of-range render call on closed engine
            std::vector<uint8_t> pixels;
            uint32_t stride = 0, w = 0, h = 0;
            Assert::IsTrue(FAILED(engine.RenderPageToBgra(0, 64, 64, pixels, stride, w, h)));
        }

        TEST_METHOD(ComputeFittedSizeEdgeCases)
        {
            const auto sq = pdf_handlers::ComputeFittedSize(100.0, 100.0, 128);
            Assert::AreEqual(128u, sq.width);
            Assert::AreEqual(128u, sq.height);

            const auto landscape = pdf_handlers::ComputeFittedSize(200.0, 100.0, 128);
            Assert::AreEqual(128u, landscape.width);
            Assert::AreEqual(64u, landscape.height);

            const auto portrait = pdf_handlers::ComputeFittedSize(100.0, 200.0, 128);
            Assert::AreEqual(64u, portrait.width);
            Assert::AreEqual(128u, portrait.height);

            const auto clampedMin = pdf_handlers::ComputeFittedSize(200.0, 100.0, 4);
            Assert::AreEqual(16u, clampedMin.width);
            Assert::AreEqual(8u, clampedMin.height);

            const auto clampedMax = pdf_handlers::ComputeFittedSize(200.0, 100.0, 10000);
            Assert::AreEqual(4096u, clampedMax.width);
            Assert::AreEqual(2048u, clampedMax.height);
        }

        TEST_METHOD(ParsePreviewCliArgsCases)
        {
            // Embedded 64-bit hex HWND + rect (CLI order: left right top bottom)
            const auto embedded = pdf_handlers::ParsePreviewCliArgs(
                L"\"C:\\My Docs\\sample file.pdf\" 00000001002345AB 10 810 20 620");
            Assert::IsTrue(embedded.valid);
            Assert::IsTrue(embedded.isEmbedded);
            Assert::AreEqual(std::wstring(L"C:\\My Docs\\sample file.pdf"), embedded.filePath);
            Assert::AreEqual(static_cast<uintptr_t>(0x00000001002345ABULL), embedded.hwndParentValue);
            Assert::AreEqual(10L, embedded.rect.left);
            Assert::AreEqual(810L, embedded.rect.right);
            Assert::AreEqual(20L, embedded.rect.top);
            Assert::AreEqual(620L, embedded.rect.bottom);

            // Embedded with 0x prefix
            const auto prefixed = pdf_handlers::ParsePreviewCliArgs(
                L"\"C:\\doc.pdf\" 0x1234ABCD 0 640 0 480");
            Assert::IsTrue(prefixed.valid);
            Assert::IsTrue(prefixed.isEmbedded);
            Assert::AreEqual(static_cast<uintptr_t>(0x1234ABCDULL), prefixed.hwndParentValue);

            // Standalone omitted args, quoted path with spaces
            const auto standalone = pdf_handlers::ParsePreviewCliArgs(
                L"\"C:\\Folder With Spaces\\my report.pdf\"");
            Assert::IsTrue(standalone.valid);
            Assert::IsFalse(standalone.isEmbedded);
            Assert::IsNull(standalone.hwndParent);
            Assert::AreEqual(std::wstring(L"C:\\Folder With Spaces\\my report.pdf"), standalone.filePath);

            // Standalone explicit 0 HWND
            const auto standaloneZero = pdf_handlers::ParsePreviewCliArgs(L"\"C:\\doc.pdf\" 0");
            Assert::IsTrue(standaloneZero.valid);
            Assert::IsFalse(standaloneZero.isEmbedded);

            // Invalid inputs
            Assert::IsFalse(pdf_handlers::ParsePreviewCliArgs(L"").valid);
            Assert::IsFalse(pdf_handlers::ParsePreviewCliArgs(L"\"C:\\doc.pdf\" nothex 0 100 0 100").valid);
            Assert::IsFalse(pdf_handlers::ParsePreviewCliArgs(L"\"C:\\doc.pdf\" 1234 0 100").valid);
        }

        TEST_METHOD(ParseThumbnailCliArgsCases)
        {
            const auto normal = pdf_handlers::ParseThumbnailCliArgs(L"\"C:\\My Folder\\a.pdf\" 256");
            Assert::IsTrue(normal.valid);
            Assert::AreEqual(std::wstring(L"C:\\My Folder\\a.pdf"), normal.filePath);
            Assert::AreEqual(256u, normal.cx);

            const auto clampLow = pdf_handlers::ParseThumbnailCliArgs(L"\"C:\\a.pdf\" 2");
            Assert::IsTrue(clampLow.valid);
            Assert::AreEqual(16u, clampLow.cx);

            const auto clampHigh = pdf_handlers::ParseThumbnailCliArgs(L"\"C:\\a.pdf\" 99999");
            Assert::IsTrue(clampHigh.valid);
            Assert::AreEqual(4096u, clampHigh.cx);

            Assert::IsFalse(pdf_handlers::ParseThumbnailCliArgs(L"\"C:\\a.pdf\"").valid);
            Assert::IsFalse(pdf_handlers::ParseThumbnailCliArgs(L"\"C:\\a.pdf\" abc").valid);
        }
    };
}
