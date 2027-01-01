/**
 * @file FontSubsystem.h
 * @brief 폰트 서비스를 정의합니다. 이 계층은 카탈로그, 면 열기, 문화권 대체 연쇄를 담당하고, 아틀라스, 셰이핑, 배치는 이후 계층이 추가합니다.
 * @details 언리얼 `FCompositeFont`(서체 + 문자 범위별 대체)와 유니티 TextCore 폴백 목록에 해당한다. 게임 스레드 또는 합류까지 독점하는 UI 그리기 태스크에서만 부른다.
 *          기동 단계 `Fonts`(Client 대상이며, 전용 서버는 글자를 그리지 않아 열지 않는다)가 `initialize` 한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/AsyncLoadResult.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Log/LogOnce.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Base/Subsystem/EngineScopeUtil.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Text/FontCatalogDef.h"
#include "Engine/Text/FontFaceMetrics.h"
#include "Engine/Text/GlyphCache.h"
#include "Engine/Text/IFontRasterizer.h"
#include "Engine/Text/SystemFontLocator.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class LocalizationSubsystem;

    /** @brief 폰트 하나를 고르는 값입니다. 패밀리 이름, 굵기, 기울기를 가집니다. 크기는 배치 인자라 여기에 없습니다. */
    REFLECT()
    struct SW_API FontDesc
    {
        REFLECT_BODY();
        PROPERTY( DisplayName = "Family", Tooltip = "Font family name from the font catalog; empty means the catalog default" )
        string _family{};
        PROPERTY( DisplayName = "Weight" )
        FontWeight _weight{ FontWeight::Regular };
        PROPERTY( DisplayName = "Slant" )
        FontSlant _slant{ FontSlant::Upright };
    };

    /**
     * @brief 폰트 하나를 찾는 순서입니다. 고른 패밀리의 면, 지금 문화권의 대체 패밀리들, 카탈로그 기본 패밀리 순서이며, 코드 포인트마다 앞에서부터 글리프가 있는 면을 씁니다.
     *        고른 패밀리가 기본 패밀리이고 문화권 목록이 그것을 적었으면 목록의 자리를 따릅니다(일본어 · 중국어: 기본 패밀리에 한자가 없어, 앞에 두면 가나 · 문장부호만 다른 글꼴로 섞인다).
     * @details 연쇄는 (패밀리, 굵기, 기울기, 문화권)마다 한 번 만들어 캐시한다. 값으로 주고받는다(캐시 테이블이 늘어나면 원소 위치가 옮겨지기 때문이다).
     */
    struct FontFallbackChain
    {
        /**
         * @brief 사슬에 담는 면 수 상한입니다. 대체 목록이 더 길면 대체의 뒤를 버리고(경고 `Text.FontFallbackOverflow`), 마지막 칸은 기본 패밀리에 남긴다.
         * @details 고른 가족 1 + 문화권 표의 대체 목록(가장 긴 줄 5) + 카탈로그 전역 대체 4 + 기본 1 = 11 을 담는다. 8 일 때는 일본어 · 중국어 화면에서
         *          Windows 가 문화권 가족을 모두 열면 전역 대체의 끝(아랍 문자)이 말없이 빠졌다.
         */
        static constexpr uint32 kMaxFaceCount = 12;

        FontFaceID _arrFace[kMaxFaceCount]{};       ///< 앞이 먼저입니다. 쓰지 않는 슬롯은 kInvalidFontFaceID 입니다.
        uint8      _arrFauxBold[kMaxFaceCount]{};   ///< 그 면의 가족에 굵은 면이 없어 일반 면을 굵게 그린다(SDF 임계값 이동)
        uint8      _arrFauxItalic[kMaxFaceCount]{}; ///< 그 면의 가족에 기운 면이 없어 기울여 그립니다.
        uint8      _faceCount{ 0 };                 ///< 쓰는 슬롯 수입니다.
        uint8      _bLoading{ SW_FALSE };           ///< 읽는 중인 글꼴이 있을 때 지었다. 그 면이 빠졌을 수 있어 글리프가 없다고 알리지 않는다(`FontSubsystem::finishPendingReads` 뒤 다시 짓는다)
        /**
         * @brief 이 사슬을 만든 문화권의 언어 꼬리표(BCP 47)입니다. 문화권 출처가 없으면 빈 글입니다.
         * @details 스타일이 언어를 적지 않은 글의 셰이핑 언어다. 사슬에 실어야 여러 배치기가 함께 도는 본문(`TextLayoutEngine::layout`)이
         *          문화권 잠금(`LocalizationSubsystem::getCurrentLanguage`)을 건마다 잡지 않고, 면과 언어가 같은 문화권의 것으로 묶인다.
         */
        string _language{};

        /** @brief @p face 의 가짜 굵게 깃발입니다. 사슬에 없는 면이면 SW_FALSE 입니다. */
        uint8 getFauxBold( FontFaceID face ) const { return findFlag( _arrFauxBold, face ); }
        /** @brief @p face 의 가짜 기울임 깃발입니다. 사슬에 없는 면이면 SW_FALSE 입니다. */
        uint8 getFauxItalic( FontFaceID face ) const { return findFlag( _arrFauxItalic, face ); }

    private:
        /** @brief @p arrFlag 에서 @p face 의 칸을 읽습니다(사슬은 같은 면을 두 번 담지 않는다). */
        uint8 findFlag( const uint8 ( &arrFlag )[kMaxFaceCount], FontFaceID face ) const
        {
            for ( uint32 index = 0; index < _faceCount; ++index )
            {
                if ( _arrFace[index] == face )
                    return arrFlag[index];
            }
            return SW_FALSE;
        }
    };

    /**
     * @class FontSubsystem
     * @brief 엔진 폰트 서비스입니다(`engine::EngineScopeUtil::getSubsystem<FontSubsystem>()`).
     * @details 폰트가 하나도 없는 기계(시스템 폰트가 없는 리눅스 CI, 서버)에서도 저장소 폰트(기본 패밀리)는 항상 열린다. 연쇄의 끝이 기본 패밀리이고,
     *          시스템 패밀리를 찾지 못하면 처음 한 번 경고하고 건너뛴다. 그 문자는 두부(글리프 0)로 그려진다.
     *          `FontLoadPolicy::OnDemand` 패밀리와, 기동이 열지 않은 시스템 글꼴 파일은 처음 고를 때 워커가 읽는다. 그동안의 연쇄에는 그 면이 없고, 도착하면 `finishPendingReads` 가 면을 열어 연쇄를 다시 짓게 한다.
     *          shortcut: 한 번 읽은 패밀리는 종료까지 상주한다. 처음 쓸 때 읽는 패밀리가 여럿 늘면 오래 안 쓴 것부터 닫는다.
     *          엔진에서는 서브시스템 `Fonts`(Client 대상)입니다 — 엔진 데이터의 글꼴 카탈로그로 서고, 쿠킹(Headless)이면 열지 않는다.
     */
    REFLECT( DevReflect )
    class SW_API FontSubsystem : public Subsystem
    {
    public:
        REFLECT_BODY( DevReflect );
        // Subsystem — 기동 단계 `Fonts`. 기본 가족(저장소 글꼴)을 못 열면 글자를 그릴 수 없으므로 기동 오류다.
        /** @brief 서브시스템 이름입니다(다른 선언의 의존 칸이 이 상수를 가리킨다). */
        SW_SUBSYSTEM_NAME( "Fonts", MemoryTag::UI );
        static constexpr SubsystemHostMask kSubsystemHost = EngineSubsystemHost::kClient;
        FontSubsystem();
        /**
         * @brief 래스터라이저(테스트는 결정적인 가짜)와 문화권 출처를 주입합니다.
         * @param pLocalization 대체 목록을 묻는 곳. nullptr 이면 문화권 대체 없이 카탈로그 기본 연쇄만 씁니다(부를 때 전역 표를 찾지 않습니다).
         */
        explicit FontSubsystem( unique_ptr<IFontRasterizer> rasterizer, const LocalizationSubsystem* pLocalization = nullptr );
        ~FontSubsystem() override;

        FontSubsystem( const FontSubsystem& )            = delete;
        FontSubsystem& operator=( const FontSubsystem& ) = delete;

        /** @brief 파일 이름으로 시스템 글꼴을 찾습니다(`SystemFontLocator::findSystemFontFile`). 없으면 빈 경로입니다. 에디터 ImGui 글꼴이 같은 색인을 쓴다. */
        [[nodiscard]] AbsolutePath findSystemFontFile( string_view fileName ) const { return _systemFontLocator.findSystemFontFile( fileName ); }

        SubsystemInitResult initializeSubsystem() override;
        void                shutdownSubsystem() override { shutdown(); }
        /** @brief 문화권 표(EngineDefaultAssets)와 팩 설정(덮어쓰기 층이 걸린 뒤의 글꼴 목록)을 읽은 뒤에 선다. 쿠킹(Headless)이면 열지 않는데, 그 순서는 높은 층인 `HeadlessSubsystem` 이 역방향으로 적는다. */
        span<const utf8* const> getSubsystemDependencies() const override;

        /** @brief 그 폰트로 코드 포인트를 그릴 면 연쇄입니다. 지금 문화권의 대체 목록을 씁니다. 시작 전이면 빈 연쇄입니다. */
        FontFallbackChain getOrCreateFallbackChain( const FontDesc& desc );
        /**
         * @brief 사슬에서 코드 포인트의 글리프를 가진 첫 면입니다.
         * @details 어디에도 없으면 사슬 첫 면 + 글리프 0(두부)이고, 코드 포인트마다 처음 한 번 경고합니다. 빈 사슬이면 kInvalidFontFaceID.
         *          여러 배치기가 함께 부른다 — 서비스를 읽기만 하고, 경고 여부를 묻는 잠금은 @p inoutReportedMissing 에 처음 드는 코드 포인트에만 잡는다.
         * @param inoutReportedMissing 부른 쪽이 들고 있는, 이미 알린 없는 코드 포인트입니다(부른 쪽마다 하나).
         */
        FontFaceID findFaceForCodepoint( const FontFallbackChain& chain, uint32 codepoint, uint32& outGlyphIndex, unordered_set<uint32>& inoutReportedMissing ) const;
        /** @brief 문화권이 바뀌면 연쇄 캐시를 비웁니다(UI 가 텍스트 버전 변경에서 부릅니다). 연 면은 그대로 둡니다. */
        void invalidateFallbackChains();
        /** @brief 워커가 다 읽은 글꼴 파일의 면을 열고 연쇄 캐시를 비웁니다. 면을 더하므로 배치 · 그리기와 겹치지 않는 자리에서 프레임마다 부릅니다(`UISubsystem::beginUpdate`). */
        void finishPendingReads();
        /** @brief 늦게 읽은 글꼴이 도착할 때마다 오르는 번호입니다. 바뀌었으면 글을 다시 배치합니다(`UILayoutContext::_fontRevision`). */
        uint32 getFontRevision() const { return _fontRevision; }

        /** @brief 시작했는지(기본 가족이 열렸는지)입니다. */
        bool isInitialized() const { return _bInitialized; }
        /** @brief 래스터라이저입니다. 생성할 때 서므로 카탈로그를 열지 않은 프로세스(헤드리스 에디터 · 도구)도 글꼴 파일의 치수를 잴 수 있다. */
        IFontRasterizer& getRasterizer() { return *_rasterizer; }
        /** @brief 글리프 캐시(SDF 아틀라스)입니다. 시작 전에는 부르지 않습니다. */
        GlyphCache& getGlyphCache() { return *_glyphCache; }

    private:
        /** @brief 연 가족 면 하나입니다(없음도 캐시해 다시 찾지 않는다). */
        struct OpenedFamilyFace
        {
            FontFaceID _face{ kInvalidFontFaceID };
            uint8      _bFauxBold{ SW_FALSE };
            uint8      _bFauxItalic{ SW_FALSE };
        };
        /** @brief 워커가 읽는 글꼴 파일 하나입니다. 읽기 작업과 함께 쥐어, 서비스가 먼저 닫혀도 작업이 쓸 자리가 남는다. */
        struct PendingFontFile
        {
            AssetID                        _assetID{};
            AsyncLoadResult<FontFaceBytes> _read{}; ///< 읽은 바이트(에셋은 힙, 시스템 글꼴은 비춘 파일). 못 읽었으면 `Failed`
            uint32                         _faceIndex{ 0 };
            uint8                          _bAssetPath{ SW_TRUE }; ///< `_assetID` 가 에셋 id 면 SW_TRUE, 시스템 글꼴의 디스크 경로면 SW_FALSE
        };
        /**
         * @brief 패밀리 이름으로 면을 엽니다. 저장소 패밀리를 먼저, 시스템 패밀리를 다음으로 봅니다. 못 찾으면 kInvalidFontFaceID 를 반환하고 처음 한 번 경고합니다. 결과(없음 포함)를 캐시합니다.
         *        파일을 읽는 중이면 경고 없이 kInvalidFontFaceID 이고 캐시하지 않습니다.
         */
        FontFaceID openFamilyFace( string_view family, FontWeight weight, FontSlant slant, uint8& outFauxBold, uint8& outFauxItalic );
        /** @brief 폰트 파일 하나를 엽니다. 등록한 메모리 파일, 에셋, 절대 경로 순서로 찾습니다. 같은 (경로, 면 번호)는 한 번만 엽니다. */
        FontFaceID openFontFile( const AssetID& assetID, uint32 faceIndex, bool bAssetPath );
        /** @brief `openFontFile` 이 게임 스레드에서 파일을 읽지 않고 열 수 있으면 true 입니다. 아니면 워커에 읽기를 걸고 false 입니다. */
        [[nodiscard]] bool tryPrepareFontFile( const AssetID& assetID, uint32 faceIndex, bool bAssetPath );
        /** @brief 처음이면 경고를 남기고 true 입니다(키 하나에 한 번). */
        [[nodiscard]] bool tryClaimWarning( const string& key ) const;
        /** @brief 연 면, 연쇄, 경고 기록을 모두 해제합니다. 다시 `initialize` 할 수 있습니다. */
        void shutdown();
        /** @brief 카탈로그 파일을 읽고 기본 패밀리를 엽니다. 기본 패밀리를 열지 못하면 false 입니다(글자를 그릴 수 없으므로 기동 오류입니다). */
        [[nodiscard]] FUNCTION( TestCallable )
        bool initialize( const AssetID& assetID );
        /** @brief 이미 읽은 카탈로그로 시작합니다(테스트와 도구). 검사와 기본 패밀리 열기는 `initialize` 와 같습니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        bool initializeFromCatalog( FontCatalogDef catalog );
        /** @brief 지금 문화권의 언어 꼬리표(BCP 47)입니다. 문화권 출처가 없으면 빈 글입니다. 문화권 잠금을 잡으므로 배치는 이것 대신 사슬에 실린 값(`FontFallbackChain::_language`)을 읽습니다. */
        FUNCTION( TestCallable )
        string getCurrentLanguage() const;

    private:
        unique_ptr<IFontRasterizer> _rasterizer;
        unique_ptr<GlyphCache>      _glyphCache; ///< 시작할 때 만들고 종료할 때 해제합니다(래스터라이저를 빌립니다).
        PROPERTY( NoSave )
        FontCatalogDef _catalog; ///< 읽은 카탈로그(자막 글꼴 감시 값과 테스트가 읽는다)
        // 아래 세 맵의 키는 해시가 아니라 원문 문자열이다(`FontSubsystemInternal::kKeySeparator` 로 이은 값) — 해시 단독 키는 부딪히면 다른 면을 조용히 돌려준다.
        unordered_map<string, OpenedFamilyFace> _mapOpenedFamilyFace; ///< (패밀리, 굵기, 기울기)에서 연 면을 찾는 맵입니다.
        PROPERTY( NoSave )
        unordered_map<string, FontFaceID>                  _mapOpenedFile;  ///< (경로, 면 번호)에서 연 면을 찾는 맵입니다. 테스트가 연 파일 수를 읽는다.
        unordered_map<string, FontFallbackChain>           _mapChain;       ///< (FontDesc, 문화권)에서 연쇄를 찾는 맵입니다.
        unordered_map<string, shared_ptr<PendingFontFile>> _mapPendingFile; ///< (경로, 면 번호)에서 워커가 읽는 중인 파일을 찾는 맵입니다.
        PROPERTY( NoSave )
        unordered_map<string, vector<uint8>> _mapMemoryFile; ///< 등록한 메모리 폰트입니다(소문자 경로에서 바이트를 찾습니다).
        PROPERTY( NoSave )
        mutable LogOnce::KeySet                _warnedOnce;               ///< 한 번 경고한 항목입니다(패밀리, 코드 포인트 — 원문 키의 해시).
        SW_NO_UNIQUE_ADDRESS SystemFontLocator _systemFontLocator;        ///< 시스템 패밀리의 파일 찾기(리눅스는 하위 폴더 색인을 든다)
        uint32                                 _fontRevision;             ///< 늦게 읽은 글꼴이 도착한 횟수
        uint8                                  _bInitialized         : 1; ///< 기본 패밀리를 열었는지 나타냅니다.
        uint8                                  _bOpeningStartupFonts : 1; ///< 기동이 대체 사슬의 파일을 여는 중입니다. 이때만 시스템 글꼴을 부른 스레드가 엽니다.
        const LocalizationSubsystem*           _pLocalization;            ///< 문화권 출처(생성자 주입, 엔진 서브시스템은 `initializeSubsystem` 이 한 번 받음. nullptr = 대체 없음)

        SW_SUBSYSTEM_SLOT( FontSubsystem, Required, GameVisible );
    };
} // namespace sw
