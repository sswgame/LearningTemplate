/**
 * @file KartTrackEditModel.h
 * @brief 카트 코스 목록(`*.karttracks.xml`)의 편집 모델 — 중심선 조절점의 자리, 한 바퀴 위의 표지(체크포인트 · 코인 · 아이템 상자 · 부스트 패드)와 노면 구간. ImGui 를 모릅니다.
 *        표지 · 구간 · 조절점의 나머지 칸(옆 비킴 · 패드 크기 · 노면 성질 · 높이)은 반사 칸 줄(`CatalogDomainEditModel::collectFieldRows`)로 고친다 — 그 줄이 읽을 런타임 값을 `KartFieldSource` 로 준다.
 * @details 조절점 값은 런타임 카탈로그(`KartTrackCatalog`)가 읽은 것을 쓴다(`<Point>` 는 문서 순서로 들어가 번호가 맞는다). 표지 · 노면 구간은 원문의 원소 하나가 한 행이다
 *          (체크포인트는 런타임이 거리 순으로 다시 세워 번호가 문서와 맞지 않는다). 트랙마다 달리는 길(`KartTrack`)을 세워 중심선 꺾은선과 길이를 준다 — 게임이 달리는 길과 같은 계산이다.
 *          범위 · 조절점 수의 판정은 로더의 것이고 기반(`CatalogDomainEditModel`)이 로더가 거절하는 편집을 넣지 않는다. 마리오 카트식 코스를 언리얼 스플라인 편집으로 고치는 자리다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"

#include "Editor/Panels/Asset/Catalog/Model/CatalogDomainEditModel.h"

#include "Game/Framework/Kits/Genre/Casual/KartRacing/KartTrack.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct TypeInfo;
} // namespace sw

namespace sw::editor
{
    /** @brief 한 바퀴 위의 한 자리에 놓는 표지의 종류입니다. 열거자 이름이 `<Track>` 아래 원소 이름이다. */
    ENUM()
    enum class KartMarkerKind : uint8
    {
        Checkpoint, ///< `<Checkpoint at>` — 지름길을 막는 문
        Coin,       ///< `<Coin at offset>`
        ItemBox,    ///< `<ItemBox at offset>`
        BoostPad,   ///< `<BoostPad at offset …>`
    };

    /** @brief 노면 구간에서 끄는 자리입니다. */
    ENUM()
    enum class KartSurfaceEdge : uint8
    {
        Start, ///< 구간의 시작(`from`)
        End,   ///< 구간의 끝(`to`)
        Span,  ///< 구간 통째(길이는 그대로)
    };

    /** @brief 표지 하나입니다. `_at` 은 한 바퀴에 대한 비율(0..1)이다. */
    struct KartMarkerRow
    {
        float32        _at{ 0.0f };
        float32        _offset{ 0.0f }; ///< 옆 비킴(m, 오른쪽이 +). 체크포인트는 0 이다
        int32          _element{ 0 };   ///< 원소 번호
        uint32         _index{ 0 };     ///< 같은 종류 안의 문서 차례 — 런타임 목록(`KartTrackDef::_listCoin` …)의 번호다
        KartMarkerKind _kind{ KartMarkerKind::Checkpoint };
    };

    /** @brief 노면 구간 하나입니다(`<Surface from to>`). 결승선을 넘어 감기는 구간과 씬 길 구간(`section`)을 읽는 구간은 행이 아니다. */
    struct KartSurfaceRow
    {
        float32 _from{ 0.0f };
        float32 _to{ 0.0f };
        int32   _element{ 0 }; ///< `<Surface>` 원소 번호
        uint32  _zone{ 0 };    ///< `<Surface>` 의 문서 차례 — 런타임 목록(`KartTrackDef::_listSurfaceZone`)의 번호다(행이 아닌 구간도 센다)
    };

    /** @brief 반사 칸 줄로 고칠 원소 하나입니다(`CatalogDomainPanel::drawFieldRows` 의 인자). 값은 다음 편집 명령까지 유효하다. */
    struct KartFieldSource
    {
        const TypeInfo* _pType{ nullptr };  ///< 원소를 읽는 런타임 정의의 형식
        const void*     _pValue{ nullptr }; ///< 그 원소를 읽은 런타임 값
        int32           _element{ 0 };      ///< 원소 번호
    };

    /** @brief 트랙 하나의 원문 원소와 달리는 길입니다. 번호는 런타임 카탈로그(`KartTrackCatalog::getAt`)와 같다. */
    struct KartTrackRow
    {
        vector<int32>          _listPoint;    ///< `<Point>` 원소 번호(조절점 순서)
        vector<KartMarkerRow>  _listMarker;   ///< 표지(종류 순, 같은 종류는 문서 순서)
        vector<KartSurfaceRow> _listSurface;  ///< 노면 구간(문서 순서)
        KartTrack              _path;         ///< 조절점으로 세운 길. 조절점이 없는 트랙(씬 스플라인을 쓴다)은 비어 있다(`isValid` 가 false)
        int32                  _element{ 0 }; ///< `<Track>` 원소 번호
    };

    /**
     * @class KartTrackEditModel
     * @brief 파일 머리말 참고. 표지 번호는 그 트랙의 `_listMarker` 번호, 조절점 번호는 `_listPoint` 번호다.
     */
    class KartTrackEditModel final : public CatalogDomainEditModel
    {
    public:
        /** @brief 체크포인트는 결승선(비율 0 · 1)에서 이만큼 안쪽까지만 간다 — 0 · 1 의 체크포인트는 트랙이 경고하고 뺀다(결승선이 이미 문이다). */
        static constexpr float32 kCheckpointMargin = 0.01f;
        /** @brief 닫힌 중심선이 되는 가장 적은 조절점 수입니다(로더가 그보다 적은 트랙을 거절한다). */
        static constexpr uint32 kMinPointCount = 3;

        explicit KartTrackEditModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction = {} );

        /** @brief 런타임 로더가 읽은 코스 목록입니다. `getTrackCount` 가 0 이면(읽지 못한 문서) 보지 않는다. */
        const KartTrackCatalog& getCatalog() const { return _catalog; }
        /** @brief 고칠 수 있는 트랙 수입니다. 읽지 못한 문서는 0 입니다. */
        uint32 getTrackCount() const { return static_cast<uint32>( _listTrack.size() ); }
        /** @brief 트랙 @p track 의 행입니다. 번호가 틀리면 nullptr 입니다(포인터는 다음 편집 명령까지 유효하다). */
        const KartTrackRow* findTrack( uint32 track ) const;
        /** @brief 트랙의 중심선 길이(m)입니다. 조절점이 없는 트랙 · 없는 번호는 0 입니다. */
        float32 getTrackLength( uint32 track ) const;

        /** @brief 조절점의 지면 자리(월드 X · Z)를 적습니다. 높이(Y)는 그대로다. */
        [[nodiscard]] bool setPointPosition( uint32 track, uint32 point, float32 x, float32 z );
        /** @brief 마지막 조절점과 첫 조절점 사이(닫는 구간)의 가운데에 조절점을 더합니다. 조절점이 없는 트랙(씬 스플라인을 쓴다)에는 더하지 않는다. */
        [[nodiscard]] bool addPoint( uint32 track );
        /** @brief 조절점을 뺍니다. `kMinPointCount` 개 아래로는 빼지 않는다. */
        [[nodiscard]] bool removePoint( uint32 track, uint32 point );
        /** @brief 한 바퀴의 @p at(0..1) 에 표지를 놓습니다(옆 비킴 0). 새 표지의 번호를 돌려줍니다. 체크포인트는 `kCheckpointMargin` 안쪽으로 맞춘다. */
        [[nodiscard]] optional<uint32> addMarker( uint32 track, KartMarkerKind kind, float32 at );
        /** @brief 표지를 한 바퀴 위에서 @p deltaAt 만큼 옮깁니다(0..1 안에서). 바뀐 것이 없으면 false 입니다. */
        [[nodiscard]] bool moveMarker( uint32 track, uint32 marker, float32 deltaAt );
        [[nodiscard]] bool removeMarker( uint32 track, uint32 marker );
        /** @brief 표지의 반사 칸(옆 비킴 · 부스트 패드의 크기)을 읽을 자리입니다. 칸이 `at` 하나뿐인 체크포인트와 없는 표지는 비어 있습니다(`at` 은 시간축에서 끈다). */
        [[nodiscard]] optional<KartFieldSource> findMarkerParams( uint32 track, uint32 marker ) const;
        /** @brief 노면 구간의 반사 칸(옆 범위 · 속도 배율 · 구름 저항 · 그립 · 종류)을 읽을 자리입니다. 없는 구간은 비어 있습니다. */
        [[nodiscard]] optional<KartFieldSource> findSurfaceParams( uint32 track, uint32 surface ) const;
        /**
         * @brief 한 바퀴의 @p at 에서 시작하는 길이 @p length(비율) 의 노면 구간을 더합니다. 새 구간의 번호를 돌려줍니다. 한 바퀴 끝을 넘으면 앞으로 당긴다(감기는 구간은 행이 아니다).
         * @details 성질은 적지 않아 정의의 기본값(속도 배율 1 — 바닥 그대로)이다. 창이 새 구간을 골라 반사 칸 줄로 성질을 적는다.
         */
        [[nodiscard]] optional<uint32> addSurface( uint32 track, float32 at, float32 length );
        [[nodiscard]] bool             removeSurface( uint32 track, uint32 surface );
        /** @brief 노면 구간의 @p edge 를 @p deltaAt 만큼 끕니다. 0..1 안에서, @p minLength 보다 짧아지지 않게 움직인다. 바뀐 것이 없으면 false 입니다. */
        [[nodiscard]] bool moveSurfaceEdge( uint32 track, uint32 surface, KartSurfaceEdge edge, float32 deltaAt, float32 minLength );

    private:
        bool loadRuntime( string_view text ) override;
        void rebuildRows() override;
        /** @brief 트랙 원소 @p trackElement 의 표지 · 노면 구간 행을 원문에서 읽어 @p outRow 에 담습니다. */
        void collectMarkers( int32 trackElement, KartTrackRow& outRow ) const;

    private:
        KartTrackCatalog     _catalog;   ///< 지금 원문을 런타임 로더로 읽은 사본
        vector<KartTrackRow> _listTrack; ///< 트랙(카탈로그 순서 = 문서 순서)
    };
} // namespace sw::editor
