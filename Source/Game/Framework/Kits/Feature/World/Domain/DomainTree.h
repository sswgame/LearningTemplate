/**
 * @file DomainTree.h
 * @brief 열린 영역의 트리(부모 세계 + 돌아갈 자리)와 소속 · 우선순위 · 닫는 차례 규칙입니다. 씬을 만지지 않는 순수 규칙이라 디렉터(`DomainDirectorComponent`)가 결과를 씬에 옮깁니다.
 * @details 참가자는 한 세계에만 있다. 새 세계 영역은 하위 레벨 하나이고, 제자리 영역은 부모의 세계에 선 경계다. 중첩은 부모 번호(`_parentSerial`)로만 둔다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"

#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Game/Framework/Kits/Feature/World/Domain/DomainCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 영역의 단계입니다. */
    ENUM()
    enum class DomainPhase : uint8
    {
        Opening, ///< 새 세계의 하위 레벨을 읽는 중이다
        Open,    ///< 참가자가 들었다
    };

    /** @brief 영역에 든 오브젝트 하나입니다. */
    REFLECT()
    struct DomainMember
    {
        REFLECT_BODY();

        PROPERTY()
        GameObjectHandle _object{};
        PROPERTY()
        float3 _returnPosition{}; ///< 들기 전 절대 자리(부모 세계). 새 세계가 닫히면 여기로 돌아간다
        PROPERTY()
        string _returnWorld{}; ///< 들기 전 든 세계(하위 레벨 이름, 비면 바탕 씬). 돌아갈 때 소속을 함께 돌린다
    };

    /** @brief 열린 영역 하나입니다. */
    REFLECT()
    struct DomainState
    {
        REFLECT_BODY();

        PROPERTY()
        vector<DomainMember> _listMember{};
        PROPERTY()
        hashed_string _defID{};
        PROPERTY()
        GameObjectHandle _caster{};
        PROPERTY()
        float3 _center{}; ///< 참가자가 사는 쪽 경계 가운데(절대). 새 세계면 하위 레벨을 놓은 자리다
        PROPERTY()
        Countdown _remaining{};
        PROPERTY()
        float32 _radius{ 0.0f };
        PROPERTY()
        uint32 _serial{ 0 };
        PROPERTY()
        uint32 _parentSerial{ 0 }; ///< 0 이면 바탕 세계
        PROPERTY()
        uint32 _slot{ 0 }; ///< 새 세계를 놓는 자리 번호
        PROPERTY()
        int32 _priority{ 0 };
        PROPERTY()
        DomainMode _mode{ DomainMode::NewWorld };
        PROPERTY()
        DomainPhase _phase{ DomainPhase::Opening };
        PROPERTY()
        bool _bTimed{ false };
        PROPERTY()
        bool _bExitAllowed{ false };
    };

    /**
     * @class DomainTree
     * @brief 열린 영역의 목록과 소속 규칙입니다. 번호(serial)는 1 부터이고 0 은 바탕 세계입니다.
     */
    REFLECT()
    class SW_KIT_API DomainTree
    {
    public:
        REFLECT_BODY();

        /**
         * @brief @p caster 가 @p def 를 엽니다. 부모는 시전자가 든 가장 깊은 영역입니다. 새 영역은 `Opening` 이며 참가자가 없습니다.
         * @return 새 번호입니다. 동시 수를 넘으면 `Conflict`, 깊이를 넘으면 `AccessDenied`, 시전자가 이미 여는 중이면 `AlreadyExists` 입니다.
         */
        [[nodiscard]] expected<uint32> open( const DomainDef& def, GameObjectHandle caster, int32 maxDepth, int32 maxConcurrent );
        /**
         * @brief @p object 를 영역 @p serial 에 들일 수 있으면 true 입니다. 부모의 세계에 있어야 하고, 조상이 아닌 다른 영역에 들었으면 우선순위가 더 높아야 합니다(시전자는 늘 됩니다).
         */
        bool canClaim( uint32 serial, GameObjectHandle object ) const;
        /** @brief @p object 를 영역에 들입니다(`canClaim` 이 참일 때). 우선순위에 진 제자리 영역에서는 빠집니다. */
        void claim( uint32 serial, GameObjectHandle object, const float3& returnPosition, string_view returnWorld );
        /** @brief 영역 @p serial 과 그 자손에서 @p object 를 뺍니다. */
        void removeMember( uint32 serial, GameObjectHandle object );
        /** @brief @p serial 과 자손을 닫는 차례(깊은 것부터)로 모읍니다. */
        void collectCloseOrder( uint32 serial, vector<uint32>& outListSerial ) const;
        /** @brief 영역 하나를 지웁니다(자손은 먼저 지운다). */
        void remove( uint32 serial );

        DomainState* find( uint32 serial );
        /** @brief @p object 가 든 가장 깊은 영역입니다(없으면 0). */
        uint32 findHolder( GameObjectHandle object ) const;
        /** @brief @p object 가 있는 세계(든 새 세계 영역 중 가장 깊은 것, 없으면 0)입니다. */
        uint32 findWorld( GameObjectHandle object ) const;
        /** @brief 영역 @p serial 의 자손 가운데 다른 세계(더 깊은 새 세계)에 사는 영역의 참가자를 정렬해 모읍니다. 그들은 @p serial 의 경계를 보지 않습니다. */
        void collectNestedWorldMembers( uint32 serial, vector<GameObjectHandle>& outListObject ) const;
        /** @brief @p caster 가 연 가장 깊은 영역입니다(없으면 0). */
        uint32 findByCaster( GameObjectHandle caster ) const;
        /** @brief 영역 @p serial 의 시전자가 그 영역의 참가자면 true 입니다. 열린 영역이 이것을 잃으면 닫습니다. */
        bool isCasterInside( uint32 serial ) const;
        /** @brief 바탕에서부터의 깊이입니다(바탕 0, 첫 영역 1). */
        int32 computeDepth( uint32 serial ) const;

        const vector<DomainState>& getDomains() const { return _listDomain; }

    private:
        bool isAncestor( uint32 ancestorSerial, uint32 serial ) const;
        /** @brief @p isMatch 인 영역 중 가장 깊은 것의 번호입니다(없으면 0). 정의와 호출은 `DomainTree.cpp` 뿐이다. */
        template <typename TMatch>
        uint32 findDeepestDomain( TMatch&& isMatch ) const;

        const DomainState* find( uint32 serial ) const;
        /** @brief 영역 @p serial 의 참가자가 사는 세계입니다. 제자리 영역은 부모의 세계입니다. */
        uint32 findWorldOfDomain( uint32 serial ) const;

    private:
        // 핸들을 든 형식이라 상태 바이트 역할을 두지 않는다. 저장은 이 형식을 든 컴포넌트 칸(`RuntimeState`)이 맡는다.
        PROPERTY()
        vector<DomainState> _listDomain{};
        PROPERTY()
        uint32 _lastSerial{ 0 };
    };
} // namespace sw
