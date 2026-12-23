#pragma once

// The visual identity for windows that draw with Direct2D. The program embeds the fonts with VisualIdentityFonts.rc.

#include "overseer_gdi.h"

#include <dwrite_3.h>
#include <wil/com.h>

namespace Overseer
{
    // The embedded fonts, for IDWriteFactory::CreateTextFormat. Null when this fails; DirectWrite then uses a system font.
    inline wil::com_ptr<IDWriteFontCollection> LoadFontCollection(IDWriteFactory* factory, HINSTANCE instance) noexcept
    {
        wil::com_ptr_nothrow<IDWriteFactory5> factory5;
        wil::com_ptr_nothrow<IDWriteInMemoryFontFileLoader> loader;
        wil::com_ptr_nothrow<IDWriteFontSetBuilder1> builder;
        if (factory == nullptr || FAILED(factory->QueryInterface(IID_PPV_ARGS(factory5.put()))) ||
            FAILED(factory5->CreateInMemoryFontFileLoader(loader.put())) ||
            FAILED(factory5->RegisterFontFileLoader(loader.get())) || // Stays registered for as long as the factory.
            FAILED(factory5->CreateFontSetBuilder(builder.put())))
        {
            return {};
        }

        for (const int id : { 202, 203 })
        {
            const HRSRC info = FindResourceW(instance, MAKEINTRESOURCEW(id), RT_RCDATA);
            const HGLOBAL resource = info != nullptr ? LoadResource(instance, info) : nullptr;
            const void* data = resource != nullptr ? LockResource(resource) : nullptr;
            wil::com_ptr_nothrow<IDWriteFontFile> file;
            if (data == nullptr ||
                FAILED(loader->CreateInMemoryFontFileReference(factory5.get(), data, SizeofResource(instance, info), nullptr, file.put())) ||
                FAILED(builder->AddFontFile(file.get())))
            {
                return {};
            }
        }

        wil::com_ptr_nothrow<IDWriteFontSet> set;
        wil::com_ptr_nothrow<IDWriteFontCollection1> collection;
        if (FAILED(builder->CreateFontSet(set.put())) || FAILED(factory5->CreateFontCollectionFromFontSet(set.get(), collection.put())))
        {
            return {};
        }
        return wil::com_ptr<IDWriteFontCollection>(collection.get());
    }
}
