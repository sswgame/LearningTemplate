/**
 * @file GlyphCache.h
 * @brief (면, 글리프 번호)에서 아틀라스 사각형과 래스터 메트릭을 찾는 테이블입니다. 없으면 래스터화해 아틀라스에 올립니다(게임 스레드 또는 합류까지 독점하는 UI 그리기 태스크).
 * @details 언리얼 `FSlateFontCache`, 유니티 TextCore 동적 아틀라스에 해당한다. "최근" 은 최근 `GlyphAtlasLayout::_retainFrameCount` 프레임 안에 찾은 글리프다.
 *          아틀라스가 가득 차면 (1) 글리프가 모두 최근이 아닌 페이지를 오래된 순으로 하나 통째로 비우고, (2) 그런 페이지가 없으면 그 글리프를 `Deferred` 로 미루고
 *          다음 `beginFrame` 에 압축한다 — 오래된 글리프 텍셀이 가장 많은 페이지 하나를 비우고 최근 글리프는 바이트를 복사해 새 자리로 옮긴다(다시 래스터화하지 않는다).
 *          한 프레임에 한 페이지만 비워 페이지 전체 업로드가 프레임마다 하나를 넘지 않는다. 자리가 또 모자라면 다음 프레임의 압축이 다음 페이지를 비운다.
 *          압축은 프레임 첫머리에만 해서 이번 프레임에 이미 그린 글리프의 사각형이 어긋나지 않고, 이번 프레임에 쓴 글리프는 어느 길에서도 버리지 않는다.
 *          (감사 RN-14: 예전에는 이번 프레임에 아직 안 찾은 페이지를 프레임 중간에 통째로 비워, 지난 프레임에 쓰고 이번 프레임 뒤쪽에 다시 쓸 글리프까지
 *          매 프레임 다시 래스터화했다 — 한글처럼 글자 수가 많은 글에서 폭주. 페이지 중간 압축은 이번 프레임 보호가 페이지마다 번져 더 나빴다.
 *          언리얼 Slate 도 아틀라스가 차면 플러시를 요청해 다음 프레임 첫머리에 비운다 — Slate 는 통째로, 여기서는 최근 글리프를 옮겨 살린다.)
 *
 *          굽기: 거리장 하나가 1 ms 를 넘어, 시간 예산이 있으면(실제 플레이) 프레임은 윤곽만 읽고 굽기를 기다리지 않는다. 읽은 윤곽은 다음 `beginFrame` 이 낮은 줄의
 *          태스크(글리프마다 하나, 차례로)로 내고, 끝난 묶음은 그 뒤의 `beginFrame` 이 프레임 상한(`setUploadLimit`)까지 아틀라스와 표에 넣는다 — 새 글리프는 몇 프레임 뒤에 나타난다. 조회한 자리에서 태스크를 내지 않는 이유는
 *          UI 그리기가 태스크라서다: 태스크 안에서 만든 태스크는 그 자식이 되어 그리기의 합류가 굽기까지 기다린다. 예산이 없으면(결정적 실행 · 테스트) 그 자리에서 굽는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/Memory/MemoryTag.h"

#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Text/FontFaceMetrics.h"
#include "Engine/Text/GlyphAtlas.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class IFontRasterizer;
    class IGlyphOutline;
    class TaskSubsystem;

    /** @brief 아틀라스에 올린 글리프 하나입니다. */
    struct CachedGlyph
    {
        GlyphAtlasRect _rect{};               ///< 빈 글리프(공백)는 크기 0
        float2         _bearingPx{};          ///< 원점에서 비트맵 왼쪽 위까지입니다(래스터 픽셀이며 SDFRasterParams::_pixelSize 기준, y 는 기준선 위가 +).
        float32        _advancePx{ 0.0f };    ///< 래스터 픽셀 전진
        uint32         _atlasGeneration{ 0 }; ///< 올리거나 옮긴 때의 아틀라스 세대입니다. 다르면 페이지가 비워졌을 수 있습니다.
        uint8          _bFailed{ SW_FALSE };  ///< 래스터화가 졌거나 페이지보다 커 사각형 없이 기억한 실패입니다. 조회는 `Failed` 를 돌려주고 다시 굽지 않는다.
        uint64         _lastUsedFrame{ 0 };   ///< 마지막으로 찾은 프레임입니다(압축 때 옮겨 살릴지의 근거).
    };

    /** @brief `GlyphCache::getOrCreateGlyph` 의 결과 상태입니다. 실패와 미룸을 가르는 것이 이유입니다 — 미룬 글리프는 다음 프레임들에 다시 부르면 나타나지만 실패는 그렇지 않습니다. */
    ENUM()
    enum class GlyphLookupStatus : uint8
    {
        Ready,    ///< 글리프가 표에 있다(`_pGlyph` 가 있다)
        Deferred, ///< 배경에서 굽는 중이거나, 이번 프레임의 예산이 다 찼거나, 아틀라스가 차 다음 프레임 첫머리에 압축한다. 글리프는 아직 없다 — 부른 쪽이 다음 프레임에 다시 그려야 한다
        Failed,   ///< 래스터화 실패나 글리프가 아틀라스 페이지보다 크다(다시 불러도 같은 결과다)
    };

    /**
     * @class GlyphCache
     * @brief 글리프 캐시입니다. `FontSubsystem` 이 하나 듭니다(`getGlyphCache()`).
     */
    REFLECT( DevReflect )
    class SW_API GlyphCache
    {
    public:
        /** @brief `GlyphCache::getOrCreateGlyph` 의 결과입니다. */
        struct Lookup
        {
            const CachedGlyph* _pGlyph{ nullptr };                   ///< `Ready` 일 때만 있습니다.
            GlyphLookupStatus  _status{ GlyphLookupStatus::Failed }; ///< 결과 상태입니다.
        };

        /** @brief 그릴 글리프 하나입니다(`createGlyphs`). */
        struct Request
        {
            FontFaceID _face{};
            uint32     _glyphIndex{ 0 };
        };

        REFLECT_BODY( DevReflect );
        /** @brief 글리프 표 · 아틀라스 페이지를 세는 용도입니다(`FontSubsystem` 과 같은 줄). 래스터화가 이 태그 구간에서 돈다 — 글자를 처음 그린 쪽(게임 · 에디터 · 디버그 글)의 용도로 잡히지 않는다. */
        static constexpr MemoryTag kMemoryTag = MemoryTag::UI;

        /** @brief @p type 의 거리장으로 글리프를 만들어 @p atlasLayout 모양의 아틀라스에 올립니다(종류 · 모양은 만들 때 정해 바뀌지 않는다). */
        GlyphCache( IFontRasterizer& rasterizer, GlyphFieldType type, const GlyphAtlasLayout& atlasLayout );
        /** @brief 배경에서 굽는 일을 기다립니다. 래스터라이저보다 먼저 없앤다. */
        ~GlyphCache();

        GlyphCache( const GlyphCache& )            = delete;
        GlyphCache& operator=( const GlyphCache& ) = delete;

        /**
         * @brief 프레임 시계를 하나 올립니다. 엔진이 게임 프레임마다 정확히 한 번 부릅니다(`Engine::Frame::beginGlyphFrame`).
         * @details 래스터화 예산과 아틀라스 페이지 사용 표시가 쓰는 프레임 번호의 유일한 출처다. 프로파일러의 프레임 수는 프로파일러가 꺼지면 늘 0 이라
         *          예산이 되살아나지 않아 새 글리프가 영영 안 만들어졌다 — 켜고 끄는 시계에서 번호를 가져오지 않는다.
         *          지난 프레임에 아틀라스가 찼으면 여기서 압축하고, 읽어 둔 윤곽의 굽기를 내고, 다 구운 글리프를 넣는다(파일 머리 참고).
         */
        void beginFrame();
        /** @brief 배경에서 굽는 일이 끝날 때까지 기다립니다. 구운 글리프는 다음 `beginFrame` 이 넣는다(소멸자 · 테스트). */
        void waitRasterize() const;
        /** @brief 지금 프레임 번호입니다(`beginFrame` 을 부를 때마다 하나 오르며 처음은 0 입니다). `getOrCreateGlyph` 의 `frameIndex` 로 넘깁니다. */
        uint64 getFrameIndex() const { return _frameIndex; }

        /**
         * @brief 글리프를 찾고, 없으면 래스터화해 아틀라스에 올립니다. 이번 프레임에 쓴 페이지로 표시합니다.
         * @details 아틀라스가 가득 차면 최근 글리프가 없는 페이지를 비워 자리를 내고, 그런 페이지가 없으면 `Deferred` 를 반환하고 다음 `beginFrame` 에 압축한다
         *          (그 프레임의 나머지 새 글리프도 래스터화하지 않고 `Deferred` — 파일 머리 참고). 압축해도 비울 것이 없으면(최근 글리프만으로 아틀라스가 찬다) 한 번 경고한다.
         *          래스터화가 실패하거나 글리프가 페이지보다 크면 `Failed` 이고, 그 실패를 표에 남겨 면을 닫을 때(`removeFace`)까지 다시 굽거나 경고하지 않는다.
         *          시간 예산(`setRasterBudgetNanoseconds`)이 있으면 새 글리프는 윤곽만 읽어 배경 굽기에 맡기고 `Deferred` 를 반환한다. 예산이 이미 찼으면 윤곽도 다음 프레임에 읽는다.
         *          프레임의 첫 새 글리프는 늘 읽는다(윤곽 하나가 예산을 넘겨도 프레임마다 하나씩은 나아간다).
         *          돌려준 포인터는 다음 `getOrCreateGlyph` 까지만 유효하다(테이블이 늘어나면 위치가 옮겨진다).
         */
        [[nodiscard]] Lookup getOrCreateGlyph( FontFaceID face, uint32 glyphIndex, uint64 frameIndex );
        /**
         * @brief 그릴 글리프를 모두 사용 표시하고, 없는 것을 한꺼번에 만듭니다(미룸 · 실패의 뜻은 `getOrCreateGlyph` 와 같다).
         * @param outListGlyph 요청마다의 결과입니다(@p listRequest 와 같은 순서 · 같은 수). 미룬 글리프는 nullptr, 실패한 글리프는 사각형 없는 항목(`_bFailed`)입니다.
         *                     캐시를 고치는 다음 호출까지만 유효하다. 나눠 칠하는 스레드는 표를 찾지 않고 이것을 읽는다 — 함께 찾으면 글리프마다 표의 경합 계수기를 같이 적는다.
         * @details 거리장은 워커에 나눠 굽고, 윤곽 읽기 · 자리 잡기 · 표 쓰기는 이 스레드가 @p listRequest 순서로 한다 — 워커 수와 무관하게 하나씩 만든 것과 같은 자리 · 같은 바이트다.
         *          시간 예산이 있으면 예산 안에서 윤곽만 읽고 굽기는 배경에 맡긴다. 있는 글리프를 먼저 모두 표시하므로, 새 글리프의 자리를 내느라 이 목록의 글리프를 비우지 않는다.
         */
        void createGlyphs( span<const Request> listRequest, uint64 frameIndex, vector<const CachedGlyph*>& outListGlyph );
        /**
         * @brief 만들거나 사용 표시를 하지 않고 찾기만 합니다. 표에 없으면 `Deferred` 입니다. 나눠 칠할 때는 부르지 않고 `createGlyphs` 의 결과를 읽습니다.
         */
        [[nodiscard]] Lookup findGlyph( FontFaceID face, uint32 glyphIndex ) const;
        /**
         * @brief 한 프레임에 새 글리프의 윤곽을 읽는 데 쓸 수 있는 시간(나노초)입니다. 0 이면 제한 없이 그 자리에서 굽습니다(테스트 · 벤치).
         * @details 굽기는 배경에서 돌아 세지 않는다. 맡길 워커가 없으면(스레드 없는 플랫폼) 굽기까지 이 예산에 센다. 프레임은 `getOrCreateGlyph` 의 `frameIndex` 로 가른다. 값의 정본은 데이터이며 부르는 쪽(`UISubsystem`)이 `gv_uiGlyphRasterBudgetMicros` 에서 넣는다.
         *          결정적 실행이면 `FrameTimeBudget` 이 이 값을 무시하고 그 프레임에 다 굽는다.
         */
        void setRasterBudgetNanoseconds( int64 budgetNanoseconds ) { _rasterBudgetNanoseconds = budgetNanoseconds; }
        /**
         * @brief `beginFrame` 한 번이 아틀라스에 넣는 배경 굽기 글리프 수의 상한입니다(처음은 제한 없음). 넘은 것은 다음 `beginFrame` 이 차례대로 잇고, 그동안 조회는 `Deferred` 입니다.
         * @details 넣은 글리프마다 업로드 구간이 하나라, 게임 스레드의 복사와 렌더 스레드의 업로드가 함께 묶인다. 그 자리에서 굽는 길(예산 없음)은 세지 않는다.
         */
        void setUploadLimit( FrameCountLimit limit ) { _uploadLimit = limit; }

        /** @brief 아틀라스입니다(렌더러에 업로드를 넘길 때 `takeUploads`). */
        GlyphAtlas& getAtlas() { return _atlas; }
        /** @brief 래스터화 인자입니다(래스터 픽셀 → em 비율 환산에 `_pixelSize`). */
        const SDFRasterParams& getRasterParams() const { return _rasterParams; }
        /** @brief 글리프를 담는 거리장 종류입니다. */
        GlyphFieldType getFieldType() const { return _atlas.getFieldType(); }

    private:
        struct RasterBatch;

        /** @brief 테이블 키는 (면 << 32) | 글리프입니다. */
        static uint64 makeKey( FontFaceID face, uint32 glyphIndex ) { return ( static_cast<uint64>( face.getValue() ) << 32 ) | glyphIndex; }
        /** @brief 표의 글리프(실패 기억 포함)를 찾아 @p frameIndex 에 썼다고 적습니다. 없으면 nullptr 입니다. */
        const CachedGlyph* markUsed( uint64 key, uint64 frameIndex );
        /** @brief 표의 줄(실패 기억 포함)을 찾기만 합니다. 없으면 nullptr 입니다. */
        const CachedGlyph* findEntry( uint64 key ) const;
        /** @brief 표의 줄을 결과로 바꿉니다. */
        static Lookup makeLookup( const CachedGlyph& glyph );
        /** @brief 표에 없는 글리프(@p listKey, 겹치지 않는다)를 만듭니다. 예산이 있으면 배경 굽기에 맡긴다. 아직 못 만든 것은 표에 없다(미룸). */
        void createMissing( span<const uint64> listKey, uint64 frameIndex );
        /** @brief @p listKey 를 이 자리에서 모두 굽고(워커와 나눈다) 아틀라스와 표에 넣습니다. */
        void rasterizeNow( span<const uint64> listKey, uint64 frameIndex );
        /** @brief @p listKey 의 윤곽을 예산 안에서 읽어 `_pPreparedBatch` 에 쌓습니다. 이미 맡긴 글리프는 건너뛴다. */
        void prepareRasterize( span<const uint64> listKey );
        /** @brief 글리프의 윤곽을 읽습니다. 읽지 못했거나 페이지보다 크면 nullptr 입니다. */
        [[nodiscard]] unique_ptr<IGlyphOutline> loadOutline( uint64 key );
        /** @brief 쌓아 둔 윤곽을 굽는 태스크를 글리프마다 하나씩, 차례로 돌게 냅니다(`beginFrame`). */
        void launchPreparedBatch();
        /** @brief 다 구운 묶음을 프레임 상한까지 넣고, 다 넣은 묶음을 없앱니다(`beginFrame`). */
        void storeFinishedBatches();
        /**
         * @brief 구운 글리프를 `_storedCount` 부터 차례로 @p inoutUploadCount 개까지 아틀라스와 표에 넣고 그 수를 줄입니다. 자리가 없으면 압축을 요청하고 남은 글리프를 버립니다.
         * @return 묶음이 끝났으면 true, 상한에 걸려 글리프가 남았으면 false 입니다.
         */
        [[nodiscard]] bool storeBatch( RasterBatch& batch, uint64 frameIndex, uint32& inoutUploadCount );
        /** @brief 배경 굽기를 맡길 작업 풀입니다. 엔진 밖이거나 워커가 없으면 nullptr 입니다. */
        static TaskSubsystem* findRasterizeTasks();
        /** @brief 구운 비트맵을 아틀라스에 올리고 표에 넣습니다. 자리가 없으면 false 입니다. 페이지보다 크면 실패로 기억하고 true 입니다. */
        [[nodiscard]] bool addRasterized( uint64 key, const SDFGlyphBitmap& bitmap, uint64 frameIndex );
        /** @brief 만들 수 없는 글리프를 사각형 없는 항목으로 기억합니다. 면을 닫을 때까지 다시 굽거나 경고하지 않는다(페이지 비우기 · 압축은 건드리지 않는다). */
        void rememberFailure( uint64 key );
        /** @brief 영역을 잡고, 자리가 없으면 글리프가 모두 최근이 아닌 가장 오래된 페이지를 통째로 비워 자리를 냅니다. 그런 페이지가 없으면 false 입니다. */
        [[nodiscard]] bool allocateOrEvictStalePage( uint32 width, uint32 height, uint64 frameIndex, GlyphAtlasRect& outRect );
        /** @brief 글리프가 @p frameIndex 기준 최근 `_retainFrameCount` 프레임 안에 쓰이지 않았는지 봅니다. */
        [[nodiscard]] bool isStale( const CachedGlyph& glyph, uint64 frameIndex ) const;
        /** @brief 오래된 글리프 텍셀이 가장 많은 페이지 하나를 비우고 그 페이지의 최근 글리프를 바이트 복사로 새 자리에 옮깁니다(프레임 첫머리에만). 그 페이지의 오래된 글리프는 표에서 지웁니다. */
        void compactStaleGlyphs( uint64 frameIndex );
        /** @brief 페이지에 있던 글리프를 모두 표에서 지우고 페이지를 비웁니다. */
        void removePage( uint32 page );

    private:
        IFontRasterizer& _rasterizer;
        PROPERTY( NoSave )
        GlyphAtlas _atlas;
        PROPERTY( NoSave )
        unordered_map<uint64, CachedGlyph> _mapGlyph;                ///< 키 = makeKey
        SDFRasterParams                    _rasterParams;            ///< 래스터화 인자(모든 글리프 같은 크기)
        vector<uint32>                     _listStaleTexelCount;     ///< 압축할 페이지를 고를 때 세는 페이지별 오래된 글리프 텍셀 수입니다. 재사용 버퍼입니다.
        vector<uint64>                     _listRetainKey;           ///< 옮겨 살릴 글리프 키를 받는 재사용 버퍼입니다.
        vector<uint8>                      _retainBytes;             ///< 옮겨 살릴 글리프 바이트를 이어 붙인 재사용 버퍼입니다(`_listRetainKey` 순서).
        int64                              _rasterBudgetNanoseconds; ///< 프레임당 새 글리프 시간 예산입니다(0 이면 제한 없음).
        FrameTimeBudget                    _rasterBudget;            ///< `_budgetFrameIndex` 프레임의 예산과 새 글리프에 쓴 시간입니다(결정적 실행이면 무제한).
        uint64                             _budgetFrameIndex;        ///< `_rasterBudget` 이 센 프레임입니다(다른 프레임 번호가 오면 새로 정합니다).
        uint64                             _frameIndex;              ///< 프레임 시계입니다(`beginFrame` 이 올린다).
        unique_ptr<RasterBatch>            _pPreparedBatch;          ///< 윤곽을 읽었고 아직 굽기를 내지 않은 글리프입니다(없으면 nullptr). 다음 `beginFrame` 이 낸다.
        vector<unique_ptr<RasterBatch>>    _listRasterBatch;         ///< 배경에서 굽는 묶음입니다(낸 순서). 끝난 것은 `beginFrame` 이 넣고 지운다.
        unordered_set<uint64>              _uniquePending;           ///< 위 두 곳에 든 글리프 키입니다. 굽는 동안 다시 물어도 한 번만 굽는다.
        FrameCountLimit                    _uploadLimit;             ///< `beginFrame` 한 번이 넣는 글리프 수입니다(`setUploadLimit`).
        uint32                             _retainFrameCount;        ///< 최근으로 치는 프레임 수입니다(`GlyphAtlasLayout::_retainFrameCount`).
        uint8                              _bCompactRequested : 1;   ///< 이번 프레임에 아틀라스가 찼다 — 다음 `beginFrame` 이 압축한다.
        uint8                              _bAtlasFullWarned  : 1;   ///< 최근 글리프만으로 찬 아틀라스를 이미 경고했다(압축이 무언가 비우면 되돌린다).
    };
} // namespace sw
