/**
 * @file MoveEditModel.h
 * @brief 기술 프레임 데이터를 담은 카탈로그(`*.moves.xml` · 격투의 `*.fighters.xml`)의 편집 모델 — 기술의 발생 · 지속 · 후딜 경계, 히트박스의 사각형과 프레임 구간, 캔슬 창 구간, 기술 · 히트박스 더하기 · 빼기. ImGui 를 모릅니다.
 * @details 값은 런타임 로더(`MoveCatalog` · `FighterCatalog`)가 읽은 그대로 보인다(기본 구간 · 범위 규칙 · 상속을 편집기가 다시 적지 않는다). 원문 편집과 "로더가 읽는 글만 받는다" 는 기반(`CatalogDomainEditModel`)의 것이다.
 *          프레임 번호는 런타임과 같이 1 부터 센다. 언리얼이 몽타주의 Notify State 구간으로 판정 창을 끄는 것, 유니티 UFE 의 Move Editor 가 프레임 막대를 고치는 것과 같은 자리다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"

#include "Editor/Panels/Asset/Catalog/Model/CatalogDomainEditModel.h"

#include "Game/Framework/Runtime/Character/Combat/MoveFrameData.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class FighterCatalog;
    struct FighterDef;
} // namespace sw

namespace sw::editor
{
    /** @brief 프레임 막대에서 끄는 자리입니다. 경계를 끌면 이웃 구간이 주고받아 전체 길이는 그대로이고, 후딜 끝만 전체 길이를 바꿉니다. */
    ENUM()
    enum class MoveFrameEdge : uint8
    {
        StartupEnd,  ///< 발생과 지속 사이 — 발생이 늘면 지속이 준다
        ActiveSpan,  ///< 지속 구간 통째 — 발생이 늘면 후딜이 준다(지속 길이는 그대로)
        ActiveEnd,   ///< 지속과 후딜 사이 — 지속이 늘면 후딜이 준다
        RecoveryEnd, ///< 후딜 끝 — 전체 길이가 바뀐다
    };

    /**
     * @class MoveEditModel
     * @brief 파일 머리말 참고. 기술 번호는 문서에 적힌 `<Move>` 의 순서이고, 히트박스 · 캔슬 창 번호는 그 기술의 목록 번호다.
     * @details 격투 카탈로그의 기술은 `<Fighter>` 아래에 있고 다른 캐릭터에게서 물려받는다. 여기 보이는 것은 문서에 `<Move>` 를 적은 기술이고, 안 적은 기술은 정의한 캐릭터의 줄에서 고친다.
     *          틀(`_abstract`)의 기술은 그것을 고치지 않고 물려받은 캐릭터가 이 문서에 있을 때 보인다.
     */
    class MoveEditModel final : public CatalogDomainEditModel
    {
    public:
        /** @brief 기술 하나의 프레임 요약입니다(첫 지속 프레임에 닿았을 때의 이득 — `MoveTimeline::computeFrameAdvantage`). */
        struct FrameSummary
        {
            int32 _totalFrames{ 0 };
            int32 _hitAdvantage{ 0 };
            int32 _blockAdvantage{ 0 };
        };

        explicit MoveEditModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction = {} );
        ~MoveEditModel();

        /** @brief `*.moves.xml` 과 `*.fighters.xml` 을 엽니다. */
        bool canOpenPath( string_view assetPath ) const override;
        /** @brief 고칠 수 있는 기술 수입니다. 읽지 못한 문서는 0 입니다. */
        uint32 getMoveCount() const { return static_cast<uint32>( _listMove.size() ); }
        /** @brief 런타임 로더가 읽은 기술 @p move 입니다. 번호는 `getMoveCount` 안이어야 하고, 참조는 다음 편집 명령까지 유효하다. */
        const MoveFrameData& getMove( uint32 move ) const;
        /** @brief 목록에 보이는 이름입니다. 기술 id 이고, 격투는 캐릭터마다 id 가 겹치므로 `<캐릭터>/<기술>` 입니다. 번호는 `getMoveCount` 안이어야 합니다. */
        const string& getMoveLabel( uint32 move ) const;
        /** @brief 새 기술을 더할 수 있는 문서인지입니다. 격투 기술은 커맨드가 필수라 여기서 더하지 않는다. */
        bool canAddMove() const;
        /** @brief 기술 @p move 의 히트박스를 문서의 그 `<Move>` 가 다 적었으면 true 입니다. 물려받은 히트박스는 정의한 곳에서 고친다. */
        bool hasOwnHitboxes( uint32 move ) const;
        /** @brief 기술 @p move 의 전체 길이와 프레임 이득입니다. */
        FrameSummary computeSummary( uint32 move ) const;

        /** @brief 프레임 막대의 @p edge 를 @p deltaFrames 만큼 끕니다. 구간은 로더의 하한(발생 · 지속 1, 후딜 0) 안에서만 움직인다. 바뀐 것이 없으면 false 입니다. */
        [[nodiscard]] bool moveFrameEdge( uint32 move, MoveFrameEdge edge, int32 deltaFrames );
        /** @brief 기술의 정수 칸 @p attribute(`startup` · `hitstun` …)를 @p value 로 적습니다. */
        [[nodiscard]] bool setMoveInteger( uint32 move, string_view attribute, int32 value );
        /** @brief 기술의 실수 칸 @p attribute(`damage` · `chip`)를 @p value 로 적습니다. */
        [[nodiscard]] bool setMoveNumber( uint32 move, string_view attribute, float32 value );
        /** @brief 히트박스의 가운데 @p center 와 크기 @p size 를 적습니다(크기는 0 이상으로 자른다). */
        [[nodiscard]] bool setHitboxRectangle( uint32 move, uint32 hitbox, const float2& center, const float2& size );
        /** @brief 히트박스가 켜지는 프레임 구간(양 끝 포함)을 적습니다. */
        [[nodiscard]] bool setHitboxFrames( uint32 move, uint32 hitbox, int32 fromFrame, int32 toFrame );
        /** @brief 캔슬 창의 프레임 구간(양 끝 포함)을 적습니다. */
        [[nodiscard]] bool setCancelFrames( uint32 move, uint32 cancel, int32 fromFrame, int32 toFrame );
        /** @brief 기술에 히트박스 하나를 더합니다. 사각형은 마지막 히트박스를 따르고(없으면 단위 상자) 구간은 적지 않아 지속 구간이다. */
        [[nodiscard]] bool addHitbox( uint32 move );
        [[nodiscard]] bool removeHitbox( uint32 move, uint32 hitbox );
        /** @brief 겹치지 않는 id 의 새 기술을 끝에 더하고 그 번호를 돌려줍니다. 더하지 못했으면 비어 있습니다(`canAddMove`). */
        [[nodiscard]] optional<uint32> addMove();
        /** @brief 기술을 뺍니다. 콤보가 그 기술을 부르면 로더가 거절해 빠지지 않는다. */
        [[nodiscard]] bool removeMove( uint32 move );

    private:
        /** @brief 기술 하나의 원문 자리(원소 번호)와 런타임 값입니다. */
        struct MoveRow
        {
            vector<int32>        _listHitbox{}; ///< `<Hitbox>` 원소(런타임 `_listHitbox` 와 같은 순서). 물려받은 것이 섞이면 비어 있다
            vector<int32>        _listCancel{}; ///< `<Cancel>` 원소(위와 같다)
            string               _label{};
            const MoveFrameData* _pMove{ nullptr }; ///< 런타임 사본 안 — 사본을 다시 읽으면 `rebuildRows` 가 다시 잇는다
            int32                _move{ 0 };        ///< `<Move>` 원소
        };

        [[nodiscard]] bool   loadRuntime( string_view text ) override;
        const AssetTypeDesc& getDocumentType() const override;
        void                 rebuildRows() override;

        /** @brief 열린 원문의 루트가 격투 카탈로그이면 true 입니다. */
        bool isFighterDocument() const;
        void rebuildMoveRows();
        void rebuildFighterRows();
        /**
         * @brief 틀(`_abstract`) @p templateID 의 기술 @p moveID 를 고치지 않고 물려받은 캐릭터입니다. 이 문서에 없으면 nullptr 입니다.
         * @details 틀은 런타임 사본에 없다. 고치지 않고 물려받은 기술의 값이 틀의 값이라 그것을 보인다.
         */
        const FighterDef* findFighterWithInheritedMove( const vector<int32>& listFighter, string_view templateID, string_view moveID ) const;
        /** @brief 기술 @p move 의 행입니다. 번호가 틀리면 nullptr 입니다. */
        const MoveRow* findRow( uint32 move ) const;
        /** @brief 프레임 구간을 원소 @p element 의 @p fromName · @p toName 속성에 적습니다(@p toFrame 은 @p fromFrame 이상으로 자른다). */
        [[nodiscard]] bool setFrameSpan( int32 element, string_view fromName, string_view toName, int32 fromFrame, int32 toFrame );

    private:
        MoveCatalog                _moveCatalog;     ///< `*.moves.xml` 을 읽은 사본
        unique_ptr<FighterCatalog> _pFighterCatalog; ///< `*.fighters.xml` 을 읽은 사본
        vector<MoveRow>            _listMove;        ///< 기술마다 한 줄(문서 순서)
    };
} // namespace sw::editor
