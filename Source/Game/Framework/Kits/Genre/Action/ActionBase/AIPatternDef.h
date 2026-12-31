/**
 * @file AIPatternDef.h
 * @brief 적 · 보스 패턴의 데이터입니다. 상태 목록, 시작 상태, 남은 체력 비율로 넘어가는 단계를 담고 `AIPatternBrain` 이 돌립니다.
 * @details 카탈로그는 `GameCatalog<AIPatternDef>` 하나를 들고 `<Pattern>` 원소를 `readXML` 로 읽는다. 키트마다 자기 상태 기계를 두지 않는다.
 *          데이터 예: `<Pattern id="gunner" start="patrol"><State id="patrol" frames="90" next="aim" onNear="aim" near="5" moveX="1"/><State id="aim" frames="20"/><Phase below="0.5" start="aim"/></Pattern>`
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;
    class XMLNode;

    template <typename TDef>
    struct PropertyReadResult;

    /** @brief 적 패턴의 상태 하나입니다. 이어지는 상태 이름은 같은 패턴 안에 있어야 합니다. */
    REFLECT()
    struct AIPatternStateDef
    {
        REFLECT_BODY();

        PROPERTY( Required, InheritKey )
        hashed_string _id{};
        PROPERTY()
        hashed_string _next{}; ///< `_frames` 가 지나면 갈 상태(비어 있으면 이 상태에 머문다)
        PROPERTY()
        hashed_string _onNear{}; ///< 플레이어가 `_nearRange` 안에 있으면 바로 갈 상태
        PROPERTY()
        hashed_string _onHit{}; ///< 맞으면 갈 상태(경직)
        PROPERTY( Name = "near", Min = 0.0 )
        float32 _nearRange{ 0.0f };
        PROPERTY( Min = -1.0, Max = 1.0 )
        float32 _moveX{ 0.0f }; ///< 이 상태의 좌우 이동(−1..1, 바라보는 쪽 기준)
        PROPERTY( Min = 0.0 )
        float32 _fireSpeed{ 10.0f }; ///< 쏘는 탄의 속도
        PROPERTY( Min = 1 )
        int32 _frames{ 60 };
        PROPERTY()
        bool _bFire{ false }; ///< 이 상태에 들어서는 프레임에 한 발 쏜다
        PROPERTY()
        bool _bAttack{ false }; ///< 이 상태 동안 근접 판정이 켜져 있다
    };

    /** @brief 보스 패턴의 단계 하나(`<Phase below="0.5" start="rage"/>`)입니다. 남은 체력 비율이 `below` 이하로 내려가면 `start` 상태로 갑니다. */
    REFLECT()
    struct AIPatternPhaseDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _start{};
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _below{ 0.5f };
    };

    /** @brief 적 패턴 하나입니다. 상태 목록과 시작 상태를 가집니다. */
    REFLECT()
    struct SW_KIT_BASE_API AIPatternDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        hashed_string _start{}; ///< 상태 목록에 있는 id 여야 한다(참조 표가 본다)
        PROPERTY( XMLForm = Repeated, Name = "State" )
        vector<AIPatternStateDef> _listState{};
        PROPERTY( XMLForm = Repeated, Name = "Phase" )
        vector<AIPatternPhaseDef> _listPhase{}; ///< 자식 `<Phase>`, `below` 가 큰 것부터 적는다

        /**
         * @brief `<Pattern>` 원소 하나를 읽습니다. 상태가 없거나, 상태 id 가 겹치거나, 단계의 차례가 틀리거나, 공격 상태가 자기 자신으로 이어지면 @p context 에 오류를 적고 실패입니다.
         * @details 시작 · 이어지는 상태 이름은 카탈로그 읽기와 쿠킹이 같이 쓰는 참조 표(`DataCatalogReferenceRules`)가 본다. `Pattern` 줄은 루트를 가리지 않으므로
         *          (`<Catalog root="*">`) 패턴을 받는 카탈로그를 더해도 표는 그대로다. `<Pattern>` 은 루트의 자식이어야 한다.
         */
        [[nodiscard]] static PropertyReadResult<AIPatternDef> readXML( const XMLNode& node, ValidationContext& context );

        /** @brief 상태 인덱스를 반환합니다. 없으면 비어 있습니다. */
        [[nodiscard]] optional<int32> findStateIndex( const hashed_string& stateID ) const;
    };
} // namespace sw
