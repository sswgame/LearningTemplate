/**
 * @file GlyphAtlas.h
 * @brief SDF 글리프 아틀라스를 정의합니다. CPU 바이트 페이지(1 채널), 스카이라인 패킹, 새로 쓴 구간, 오래된 페이지 비우기를 담당합니다.
 * @details GPU 를 모른다. 렌더러(Renderer/Canvas)가 프레임마다 `takeUploads` 의 구간 바이트를 받아 자기 미러 페이지와 텍스처에 반영한다.
 *          그래서 게임 스레드가 페이지를 고치는 동안 렌더 스레드가 같은 바이트를 읽는 일이 없다(패킷에 사본이 실린다).
 *          스카이라인(bottom-left): 페이지의 "윤곽선" 마디 목록에서 사각형 윗변이 가장 낮아지는 위치를 고른다. 글리프처럼 높이가 비슷한 작은 사각형에 알맞다
 *          (Jukka Jylänki, "A Thousand Ways to Pack the Bin").
 */
#pragma once
#include "Core/Concurrency/atomic.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Text/FontFaceMetrics.h"

namespace sw
{
    /**
     * @brief 아틀라스 페이지의 모양과 비우기 정책입니다 — 한 변(텍셀), 페이지 수 상한, 비울 때 살리는 최근 프레임 수.
     *        값은 폰트 카탈로그(`FontCatalogDef::_glyphAtlasPageSize` · `_glyphAtlasMaxPageCount` · `_glyphRetainFrameCount`)가 정본이다.
     * @details 예전에는 1024² × 8 상수였다. CJK 처럼 글리프가 많으면 페이지 비우기가 잦아 흔들린다 — 언리얼 Slate 는 아틀라스 크기 · 수를 설정으로 둔다(감사 RN-14).
     */
    struct GlyphAtlasLayout
    {
        uint32 _pageSize{ 0 };         ///< 페이지 한 변(텍셀, `kMinPageSize` ~ `kMaxPageSize`). SDF(R8)면 페이지 한 변² 바이트, MSDF(RGBA8)면 4 배
        uint32 _maxPageCount{ 0 };     ///< 이 수를 넘으면 오래된 페이지를 비운다(1 ~ `kMaxPageCount`)
        uint32 _retainFrameCount{ 0 }; ///< 페이지를 비울 때 최근 이만큼의 프레임 안에 쓴 글리프는 다른 자리로 옮겨 살린다(1 ~ `kMaxRetainFrameCount`, `GlyphCache` 가 쓴다)

        static constexpr uint32 kMinPageSize         = 64;
        static constexpr uint32 kMaxPageSize         = 8192; ///< 스카이라인 마디 · 업로드 구간이 uint16 이고 GPU 텍스처 한 변 상한 안이다
        static constexpr uint32 kMaxPageCount        = 256;  ///< 페이지 번호가 uint16 이고 bindless 칸을 아틀라스가 다 먹지 않게
        static constexpr uint32 kMaxRetainFrameCount = 600;  ///< 이보다 길면 오래된 글리프가 거의 안 버려져 비우기가 자리를 못 낸다

        /** @brief 범위 안인지 봅니다. */
        bool isValid() const
        {
            return _pageSize >= kMinPageSize && _pageSize <= kMaxPageSize && _maxPageCount >= 1 && _maxPageCount <= kMaxPageCount && _retainFrameCount >= 1 &&
                   _retainFrameCount <= kMaxRetainFrameCount;
        }
    };

    /** @brief 아틀라스 안의 사각형 하나입니다(페이지와 텍셀 좌표). */
    struct GlyphAtlasRect
    {
        uint16 _page{ 0 };
        uint16 _x{ 0 };
        uint16 _y{ 0 };
        uint16 _width{ 0 };
        uint16 _height{ 0 };
    };
} // namespace sw

namespace sw
{
    /** @brief 렌더러에 넘기는 업로드 한 건입니다. 페이지의 한 구간과 그 바이트 사본(빈틈없는 행)을 가집니다. */
    struct GlyphAtlasUpload
    {
        vector<uint8> _bytes{};                 ///< 구간 바이트 사본입니다(행 우선이며 `_width` × `_bytesPerTexel` 바이트 행).
        uint8         _bytesPerTexel{ 1 };      ///< 텍셀당 바이트입니다(SDF 1, MSDF 4). 렌더러가 페이지 텍스처 형식을 이것으로 고른다.
        uint16        _page{ 0 };               ///< 페이지 번호입니다.
        uint16        _x{ 0 };                  ///< 구간 왼쪽(텍셀)
        uint16        _y{ 0 };                  ///< 구간 위(텍셀)
        uint16        _width{ 0 };              ///< 구간 너비입니다.
        uint16        _height{ 0 };             ///< 구간 높이입니다.
        uint16        _pageSize{ 0 };           ///< 페이지 한 변(텍셀)입니다. 렌더러 거울이 페이지 텍스처 크기와 행 폭을 이것으로 정한다.
        uint8         _bWholePage{ SW_FALSE };  ///< 페이지를 새로 만들었거나 비웠는지 나타냅니다. 그러면 렌더러는 페이지 텍스처를 (다시) 만들고 전체를 올립니다.
        uint8         _bFullUpload{ SW_FALSE }; ///< 모든 페이지를 통째로 담은 묶음(`requestFullUpload` 의 답)입니다. 렌더러 거울은 앞 묶음을 놓쳤어도 이 묶음부터 다시 맞는다.
        uint64        _sequence{ 0 };           ///< 이 업로드가 속한 묶음 번호(`takeUploads` 한 번 = 한 묶음, 1 부터)입니다. 렌더러 거울은 번호가 건너뛰면 묶음을 놓친 것으로 안다.
    };
} // namespace sw

namespace sw
{
    /**
     * @class GlyphAtlas
     * @brief 글리프 거리장(SDF 는 R8, MSDF 는 RGBA8)을 담는 페이지 모음입니다(게임 스레드 전용).
     * @details 종류는 만들 때 정하고 바뀌지 않는다 — 페이지 형식이 모두 같아야 사각형 하나가 어느 페이지에 있든 같은 셰이더 경로로 그려진다.
     */
    class SW_API GlyphAtlas
    {
    public:
        static constexpr uint32 kPadding = 1; ///< 글리프 사이 빈 텍셀(쌍선형 표본이 이웃을 읽지 않게)

        /** @brief @p kind 의 거리장을 @p layout 모양의 페이지에 담습니다. 모양이 범위 밖이면 멈춘다(카탈로그 검사가 먼저 막는다). */
        GlyphAtlas( GlyphFieldKind kind, const GlyphAtlasLayout& layout );

        /**
         * @brief @p width × @p height 영역을 잡습니다(여백은 이쪽이 더합니다). 지금 페이지들에 자리가 없으면 페이지를 늘립니다.
         * @return 최대 페이지까지 다 차서 자리가 없으면 false 입니다. 부르는 쪽(GlyphCache)이 `clearPage` 로 자리를 낸 뒤 다시 부릅니다.
         */
        [[nodiscard]] bool allocate( uint32 width, uint32 height, GlyphAtlasRect& outRect );
        /** @brief 잡은 영역에 바이트를 씁니다(행 우선, 빈틈없는 행 — 행마다 영역 너비 × 텍셀당 바이트). 업로드 구간으로 기록합니다. */
        void write( const GlyphAtlasRect& rect, const uint8* pBytes );
        /** @brief 영역의 바이트를 @p pOutBytes 에 복사합니다(`write` 와 같은 배치). 비우기 전에 살릴 글리프를 떠 둘 때 씁니다. */
        void read( const GlyphAtlasRect& rect, uint8* pOutBytes ) const;
        /** @brief 그 페이지를 @p frameIndex 에 썼다고 적습니다(비우기 순서의 근거). 더 늦은 프레임이 이미 적혀 있으면 그대로 둡니다(옮겨 온 지난 글리프가 이번 프레임 사용 표시를 되돌리지 않게 — 이번 프레임 글리프를 지키는 근거). */
        void markPageUsed( uint32 page, uint64 frameIndex );
        /** @brief 마지막 사용이 @p beforeFrame 보다 이른 페이지를 오래 안 쓴 순서로 @p outListPage 에 채웁니다(앞을 비웁니다). 없으면 빈다. */
        void listEvictablePages( uint64 beforeFrame, vector<uint32>& outListPage ) const;
        /** @brief 페이지를 비웁니다 — 바이트 · 스카이라인 · 사용 프레임을 처음으로 되돌리고 세대(`getGeneration`)를 올리며 그 페이지 전체 업로드를 기록합니다. */
        void clearPage( uint32 page );

        /**
         * @brief 지난 호출 뒤 바뀐 구간들을 바이트 사본과 함께 @p outListUpload 뒤에 붙이고 비웁니다(게임 스레드가 패킷을 채울 때). 붙인 것이 있으면 한 묶음 번호를 매깁니다.
         * @details 업로드는 차분이라 한 묶음이라도 렌더러에 닿지 않으면 거울이 영영 어긋난다(그 구간의 글자가 빈칸으로 남는다). 그래서 묶음마다 번호를 붙이고,
         *          렌더러가 건너뛴 번호를 보면 `requestFullUpload` 로 전체를 다시 청한다 — 패킷이 어느 길에서 버려지든 다음 묶음에서 스스로 맞는다.
         */
        void takeUploads( vector<GlyphAtlasUpload>& outListUpload );
        /** @brief 다음 `takeUploads` 가 모든 페이지를 통째로 내게 합니다. 렌더 스레드가 부르는 유일한 함수입니다(원자 표시만 한다). */
        void requestFullUpload() { _bFullUploadRequested.store( true, std::memory_order_release ); }

        /** @brief 이 아틀라스가 담는 거리장 종류입니다. */
        GlyphFieldKind getFieldKind() const { return _kind; }
        /** @brief 텍셀당 바이트입니다(SDF 1, MSDF 4). */
        uint32 getBytesPerTexel() const { return getFieldBytesPerTexel( _kind ); }
        /** @brief 페이지 한 변(텍셀)입니다. 글리프 UV 는 이 값으로 나눈다. */
        uint32 getPageSize() const { return _layout._pageSize; }
        /** @brief 지금 페이지 수입니다. */
        uint32 getPageCount() const { return static_cast<uint32>( _listPage.size() ); }
        /** @brief 페이지 바이트입니다(`getPageSize`² × 텍셀당 바이트, 행 우선). */
        const uint8* getPageBytes( uint32 page ) const { return _listPage[page]._bytes.data(); }
        /** @brief 페이지를 비울 때마다 오릅니다. 칠해 둔 글자 사각형이 이 값과 다르면 다시 칠합니다. */
        uint32 getGeneration() const { return _generation; }

    private:
        struct SkylineNode
        {
            uint16 _x{ 0 };
            uint16 _y{ 0 };
            uint16 _width{ 0 };
        };

        struct Page
        {
            vector<uint8>          _bytes{};                    ///< 페이지 바이트(0 = 가장 먼 바깥)
            vector<SkylineNode>    _listSkyline{};              ///< 스카이라인 마디(x 순)
            vector<GlyphAtlasRect> _listDirty{};                ///< 이번 프레임에 쓴 구간(업로드 때 하나로 합치지 않는다)
            uint64                 _lastUsedFrame{ 0 };         ///< 마지막으로 쓴 프레임입니다.
            uint8                  _bWholePageDirty{ SW_TRUE }; ///< 페이지 전체를 올려야 하는지 나타냅니다(새 페이지, 비운 페이지).
        };

        /** @brief 빈 페이지를 하나 더합니다(스카이라인 = 바닥 한 마디). */
        void addPage();
        /** @brief 페이지 하나에서 영역을 찾고 스카이라인을 고칩니다. */
        [[nodiscard]] static bool allocateInPage( Page& page, uint32 pageSize, uint32 width, uint32 height, uint16& outX, uint16& outY );
        /** @brief 마디 @p nodeIndex 에서 시작해 너비 @p width 가 들어가면 그 위치의 바닥 높이를 반환합니다. */
        [[nodiscard]] static bool findFitHeight( const Page& page, uint32 pageSize, size_t nodeIndex, uint32 width, uint32 height, uint32& outY );

    private:
        vector<Page>     _listPage;
        GlyphAtlasLayout _layout;
        GlyphFieldKind   _kind;
        uint32           _generation;
        uint64           _uploadSequence;       ///< 마지막으로 낸 묶음 번호입니다(0 = 아직 없음).
        atomic<bool>     _bFullUploadRequested; ///< 렌더러 거울이 묶음을 놓쳤다(`requestFullUpload`)
    };
} // namespace sw
