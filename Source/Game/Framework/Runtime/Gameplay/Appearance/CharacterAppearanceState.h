/**
 * @file CharacterAppearanceState.h
 * @brief 캐릭터 하나의 외형 상태입니다. 펼친 프리셋과 형상 변경, 외형 상태를 보관하고, 장비와 데이터와 입력의 버전이 바뀔 때만 다시 해석합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Identity/IdentityToken.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/CharacterAppearanceCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/ResolvedAppearance.h"

namespace sw
{
    class AppearanceDatabase;
    class Equipment;

    /** @brief 이번 해석에서 새로 떨어져 나간 부품입니다. 지난 해석에서는 붙어 있었습니다. 소켓 부착을 해제하고 충격 힌트와 함께 물리로 넘깁니다. */
    struct AppearanceDetachEvent
    {
        ResolvedDetachedPart _part{};
    };

    /**
     * @class CharacterAppearanceState
     * @brief 외형 컴포넌트가 보관하는 상태입니다. `update` 는 장비의 `getRevision`, 데이터의 `getRevision`, 입력 버전이 그대로이면 아무것도 하지 않습니다.
     * @details 떨어져 나감 이벤트는 "지난 해석에 붙어 있던 부품이 이번에 떨어짐" 일 때만 낸다. 이미 부서진 채로 스폰된 NPC 에는 이벤트가 없다.
     */
    class SW_GAME_API CharacterAppearanceState
    {
    public:
        CharacterAppearanceState();

        /**
         * @brief 프리셋을 처음부터 입힙니다. 데이터베이스는 기억하지 않고 정체성 토큰(`AppearanceDatabase::getInstanceID`)만 든다 — 데이터 서비스가 모듈과 함께 먼저 사라져도 허공을 가리키는 포인터가 남지 않는다.
         *        해석은 늘 부르는 쪽이 그 프레임에 찾은 데이터베이스를 넘겨 한다(`update`).
         */
        void initialize( const AppearanceDatabase& database, const ExpandedAppearance& spec );
        /** @brief 프리셋을 바꿔 입힙니다. 런타임에 프리셋을 교체하는 것이며, 같은 해석 경로를 씁니다. 지금 사양과 값이 같으면 아무것도 하지 않습니다(다음 `update` 가 다시 해석하지 않는다). */
        void setSpec( const ExpandedAppearance& spec );
        /** @brief 캐릭터의 꾸미기 값을 바꿉니다. */
        void setCustomization( const CustomizationValueSet& values );
        /**
         * @brief 넘길 장비가 바뀌었다고 알립니다(`CharacterAppearanceComponent::setEquipment`). 다음 `update` 는 반드시 다시 해석합니다.
         * @details `update` 는 장비를 주소와 판 번호로 견준다. 지운 장비 자리에 새 장비가 같은 판 번호로 오면 주소가 같아 옛 해석이 남는다(데이터베이스는 그래서 정체성 토큰을 쓴다).
         */
        void markEquipmentChanged() { ++_specRevision; }

        /**
         * @brief 바뀐 것이 있으면 다시 해석합니다. @p pEquipment 가 있으면 그 슬롯이 프리셋의 장비 구성을 덮어씁니다. 다시 해석했으면 true 입니다.
         * @details @p database 는 `initialize` 에 넘긴 것과 같은 객체여야 한다(`usesDatabase`) — 아니면 오류를 남기고 false 입니다(다른 데이터로 조용히 해석하지 않는다).
         */
        bool update( const AppearanceDatabase& database, const Equipment* pEquipment );
        /**
         * @brief 다음 `update` 가 걸 해석을 미리 만듭니다. `getResolved` · 이벤트는 그대로다. 입력이 그대로면 다시 만들지 않고, 이어지는 `update` 는 걸기만 합니다. 새로 해석했으면 true 입니다.
         * @details 새 차림의 부품을 여러 프레임에 걸쳐 준비하는 동안 지난 해석을 읽는 쪽(소켓 · 표면 · 보임)이 흔들리지 않게 한다.
         */
        bool prepare( const AppearanceDatabase& database, const Equipment* pEquipment );
        /** @brief 미리 만든 해석입니다. 없으면 지금 해석입니다. */
        const ResolvedAppearance& getNextResolved() const { return _next.has_value() ? *_next : _resolved; }
        /** @brief 쌓인 떨어져 나감 이벤트를 꺼냅니다. */
        void takeDetachEvents( vector<AppearanceDetachEvent>& outListEvent );

        const ResolvedAppearance& getResolved() const { return _resolved; }
        const ExpandedAppearance& getSpec() const { return _spec; }
        /** @brief 해석 결과가 바뀔 때마다 오르는 번호입니다(`initialize` 로 비울 때도 오른다 — 줄지 않으므로 결과에서 파생한 값의 캐시 열쇠로 쓴다). */
        uint32 getResolvedSerial() const { return _resolvedSerial; }
        /** @brief `initialize` 로 받은 데이터베이스가 @p database 와 같은 객체인가(번호 비교 — 주소가 재사용돼도 속지 않는다). 아직 받지 않았으면 false 입니다. */
        bool usesDatabase( const AppearanceDatabase& database ) const;

    private:
        void collectDetachEvents( const ResolvedAppearance& previous, const ResolvedAppearance& current );

    private:
        ExpandedAppearance            _spec;
        ResolvedAppearance            _resolved;
        optional<ResolvedAppearance>  _next; ///< `prepare` 가 만들었고 아직 걸지 않은 해석. 아래 판 번호는 이것이 있으면 이것의 것이다
        vector<AppearanceDetachEvent> _listPendingEvent;
        IdentityToken                 _databaseID;
        const Equipment*              _pLastEquipment;
        uint32                        _specRevision;
        uint32                        _resolvedSpecRevision;
        uint32                        _resolvedDatabaseRevision;
        uint32                        _resolvedEquipmentRevision;
        uint32                        _resolveCount; ///< `initialize` 뒤 건 해석 수
        uint32                        _resolvedSerial;
    };
} // namespace sw
