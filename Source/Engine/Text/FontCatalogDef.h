/**
 * @file FontCatalogDef.h
 * @brief 폰트 카탈로그를 정의합니다. 패밀리 이름에서 저장소 폰트 면 파일을 찾고, 시스템 패밀리 이름에서 플랫폼별 파일 이름(OS 폰트 폴더)을 찾습니다.
 * @details 기본 테이블은 `engine/fonts/font_catalog.xml`(`EngineDefaultAssets::_fontCatalog`)이다. 문화권 테이블(`engine.cultures.xml`)의 `fonts` 패밀리 이름은
 *          이 테이블의 패밀리나 시스템 패밀리에 있어야 쓰인다(없으면 `FontSubsystem` 이 처음 한 번 경고하고 건너뛴다).
 *          엔진 테이블의 저장소 폰트는 라틴 · 한글 기본 패밀리와 화면 아이콘이고(라이선스는 docs/agents/FolderLayout.md "5 콘텐츠"), 한자 · 가나 · 아랍 문자는 시스템 패밀리가 맡는다.
 *          게임이 더하는 패밀리는 덮어쓰기 층(`_listAssetLayer`)이 이 테이블에 이름을 열쇠로 얹는다 — 엔진 팩은 다른 팩을 가리킬 수 없다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"
#include "Engine/Text/FontFaceMetrics.h"
#include "Engine/Text/GlyphAtlas.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;

    /**
     * @brief 저장소 폰트 면 하나입니다. 굵기, 기울기, 파일을 가집니다.
     * @code
     *     <FontFaceDef _weight="Regular" _slant="Upright" _path="guid:…" />
     * @endcode
     */
    REFLECT()
    struct SW_API FontFaceDef
    {
        REFLECT_BODY();
        /** @brief 글꼴 파일을 가리키는 참조(`AssetRef<FileAsset>`)의 대상 종류입니다. 글꼴은 공유 캐시에 올리지 않아(`FontSubsystem` 가 연다) 표에 올리지 않고 참조의 검사에만 쓴다. */
        struct FileAsset
        {
            static constexpr AssetSuffix kArrAssetSuffix[] = {
                {".ttf", AssetSuffixRole::Plain},
                {".otf", AssetSuffixRole::Plain},
                {".ttc", AssetSuffixRole::Plain},
            };
            static constexpr AssetTypeDesc kAssetType{ "FontFile", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), 0, {}, {} };
        };

        PROPERTY( Tooltip = "Weight this face draws" )
        FontWeight _weight{ FontWeight::Regular };
        PROPERTY( Tooltip = "Slant this face draws" )
        FontSlant _slant{ FontSlant::Upright };
        PROPERTY( Min = 0, Tooltip = "Face index inside a collection file (.ttc); 0 otherwise" )
        uint32 _faceIndex{ 0 };
        PROPERTY( Tooltip = "Font file (.ttf, .otf, .ttc)" )
        AssetRef<FileAsset> _path;
    };

    /** @brief 저장소 폰트 패밀리의 파일을 읽는 때입니다(언리얼 `EFontLoadingPolicy` 자리). */
    ENUM()
    enum class FontLoadPolicy : uint8
    {
        Startup,  ///< 기동 때 읽어 상주시킨다. 늘 쓰거나, 없는 동안 대신 그릴 글꼴이 없는 패밀리(화면 아이콘)
        OnDemand, ///< 스타일이 처음 고를 때 워커가 읽고, 그동안은 대체 연쇄로 그린다. 일부 화면만 쓰는 패밀리
    };

    /** @brief 저장소 폰트 패밀리 하나입니다. 이름과 면들을 가집니다(언리얼 `FCompositeFont` 의 서체 하나, 유니티 Font Asset 하나에 해당). */
    REFLECT()
    struct SW_API FontFamilyDef
    {
        REFLECT_BODY();
        PROPERTY( InheritKey, Tooltip = "Family name text styles and the culture table pick it by" )
        string _name{};
        PROPERTY( Tooltip = "Faces of this family (weights and slants)" )
        vector<FontFaceDef> _listFace;
        PROPERTY( Tooltip = "When the font files are read: Startup keeps them resident, OnDemand reads them in the background the first time a style picks the family (the fallback chain draws until then)" )
        FontLoadPolicy _loadPolicy{ FontLoadPolicy::Startup };
    };

    /** @brief 시스템 폰트 패밀리의 한 플랫폼 면입니다(`SystemFontFamilyDef::_listPlatformFace`). 플랫폼 이름은 `build::kPlatformName` 과 같다. */
    REFLECT()
    struct SW_API SystemFontFaceDef
    {
        REFLECT_BODY();
        PROPERTY( Required, Tooltip = "Platform name (build::kPlatformName: Windows, Linux, Android, Web)" )
        string _platform{};
        PROPERTY( Required, Tooltip = "Regular face file name in the platform font folders" )
        string _regular{};
        PROPERTY( Tooltip = "Bold face file name (empty = draw the regular face bold)" )
        string _bold{};
        PROPERTY( Min = 0, Tooltip = "Face index inside a collection file (.ttc)" )
        uint32 _faceIndex{ 0 };
    };

    /**
     * @brief OS 시스템 폰트 패밀리 하나입니다. 플랫폼마다 일반 면과 굵은 면의 파일 이름을 가지며, 그 플랫폼 줄이 없으면 그 플랫폼에 없다는 뜻입니다.
     * @details 파일은 `SystemFontLocator` 가 OS 폰트 폴더에서 찾는다(리눅스는 하위 폴더까지). 기운 면은 적지 않는다. 기울임은 배치가 기울여 그린다.
     *          플랫폼마다 칸을 두지 않고 플랫폼 이름 줄로 둔다 — 대상이 늘 때 형식이 바뀌지 않는다(텍스처 대상 표와 같은 모양).
     */
    REFLECT()
    struct SW_API SystemFontFamilyDef
    {
        REFLECT_BODY();
        PROPERTY( InheritKey, Tooltip = "Family name the culture table lists" )
        string _name{};
        PROPERTY( Tooltip = "Face files per platform; a platform without a row does not have this family" )
        vector<SystemFontFaceDef> _listPlatformFace{};

        /** @brief 플랫폼 @p platformName 의 면입니다. 없으면 nullptr 입니다. */
        [[nodiscard]] const SystemFontFaceDef* findPlatformFace( string_view platformName ) const;
    };

    /** @brief 폰트 카탈로그 한 벌입니다. */
    REFLECT()
    struct SW_API FontCatalogDef : public ReflectedXMLAsset<FontCatalogDef>
    {
        REFLECT_BODY();
        PROPERTY( Tooltip = "Family used when a style names none and at the end of every fallback chain" )
        string _defaultFamily{};
        PROPERTY( Tooltip = "Font families shipped in the packs" )
        vector<FontFamilyDef> _listFamily;
        PROPERTY( Tooltip = "Families looked up in the operating system font folders" )
        vector<SystemFontFamilyDef> _listSystemFamily;
        /**
         * 모든 문화권의 대체 연쇄 끝(문화권 표의 `fonts` 뒤, 기본 패밀리 앞)에 붙는 마지막 대체 패밀리입니다 — UI 가 영어여도 한글 IME · 다른 문자 이름을 상자 없이 그린다
         * (언리얼 컴포지트 폰트의 문자별 하위 폰트 · Godot 시스템 대체 · OS 의 last resort 자리). 없는 패밀리는 건너뛴다.
         */
        PROPERTY( Tooltip = "Families appended to every culture's fallback chain (after the culture's own fonts) so text in another script still draws" )
        vector<string> _listGlobalFallbackFamily;
        PROPERTY( Tooltip = "Distance field the glyph atlas holds: Sdf (single channel, cheap) or MSDF (multi channel RGBA, sharp corners on large text; costs more per new glyph and 4x atlas memory)" )
        GlyphFieldType _glyphField{ GlyphFieldType::Sdf };
        PROPERTY( Required, Min = GlyphAtlasLayout::kMinPageSize, Max = GlyphAtlasLayout::kMaxPageSize,
                  Tooltip = "Glyph atlas page side in texels (GlyphAtlasLayout). Larger pages hold more glyphs before eviction; memory is side squared per page (x4 for MSDF)" )
        uint32 _glyphAtlasPageSize{ 0 };
        PROPERTY( Required, Min = 1, Max = GlyphAtlasLayout::kMaxPageCount, Tooltip = "Glyph atlas page count before the least recently used page is evicted (CJK text needs more)" )
        uint32 _glyphAtlasMaxPageCount{ 0 };
        PROPERTY( Required, Min = 1, Max = GlyphAtlasLayout::kMaxRetainFrameCount,
                  Tooltip = "When the glyph atlas is full and a page is evicted, glyphs used within this many recent frames are copied to free space instead of being dropped and re-rasterized" )
        uint32 _glyphRetainFrameCount{ 0 };

        /** @brief 패밀리 이름이 비지 않고 겹치지 않는지(저장소와 시스템 합쳐), 저장소 패밀리마다 면이 있고 경로가 비지 않는지, 기본 패밀리가 기동 때 읽는 저장소 패밀리인지, 아틀라스 페이지 모양이 범위 안인지 검사합니다. */
        void validate( ValidationContext& context ) const;

        /** @brief 이름의 저장소 가족입니다(대소문자 무시). 없으면 nullptr. */
        const FontFamilyDef* findFamily( string_view name ) const;
        /** @brief 이름의 시스템 가족입니다(대소문자 무시). 없으면 nullptr. */
        const SystemFontFamilyDef* findSystemFamily( string_view name ) const;
    };
} // namespace sw
