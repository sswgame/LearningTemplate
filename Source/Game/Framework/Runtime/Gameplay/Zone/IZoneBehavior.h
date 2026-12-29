/**
 * @file IZoneBehavior.h
 * @brief 지역 모듈의 처리기 계약 · 등록입니다(읽을 때 컴파일한 프로필 `ZoneCompiledProfile` 은 ZoneCompiledBehavior.h). 처리기는 모듈 종류마다 하나이고 서로를 모릅니다.
 * @details 처리기는 자기 매개변수 표(이름 · 형식 · 기본값)를 선언하고, 읽기가 그 표로 프로필을 검사한다 — 모르는 매개변수 · 빠진 필수 · 틀린 식 · 모르는 동작 · 카탈로그에 없는
 *          이펙트 · 스킬은 로드 실패다. 수치 칸은 조건식과 같은 문법 · 문맥의 식이다(`ConditionExpr` 의 산술): 대상 속성(`zoneAttribute(Target, FireResist)`), 태그(`tag(State.Fireproof)`),
 *          위치 값(`zoneDepth01` · `distanceToCenter` · `immersion` · `timeInside`), 접촉 세기(`impactSpeed` · `contactNormal`), 날씨 · 플래그.
 *          처리기는 사건(진입 · 체류 · 이탈)을 받고, 조건 전환(조건이 참/거짓이 되는 순간)은 처리기의 기억(`ZoneBehaviorMemory`)으로 낸다. 같은 처리 길을 볼륨 · 표면 · 런타임 영역이
 *          모두 지난다(`ZoneTracker`). 새 효과는 처리기 하나 — `SW_GAME_ZONE_BEHAVIOR` 한 줄로 오른다(언리얼 GAS 이펙트 Component · 유니티 Volume Override 의 자리, 기억).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Registry/NamedEntryRegistry.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"

#include "Engine/Gameplay/Behavior/ConditionExpr.h"
#include "Engine/Gameplay/Behavior/GameActionCall.h"
#include "Engine/Gameplay/Behavior/GameplayContext.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Gameplay/Zone/ZoneCompiledBehavior.h"
#include "Game/Framework/Runtime/Gameplay/Zone/ZoneProfile.h"

namespace sw
{
    class AbilityCatalog;
    class GameObject;
    class GameObjectManager;
    class IZoneBehavior;
    enum class GameplayAuthority : uint8; // 판정 자리(`GameplayAuthority.h`) — 처리기가 고른다

    namespace shadermath
    {
        struct VFXForceField; // `shared/effects/vfx_module_math.hlsli` — CPU · GPU 가 함께 읽는 힘장
    } // namespace shadermath

    /** @brief 처리기가 대상 · 모듈 하나마다 드는 작은 기억입니다(주기 · 조건 전환 · 지연). */
    struct ZoneBehaviorMemory
    {
        Countdown _timer{};               ///< 다음 주기까지 남은 시간
        float32   _heldSeconds{ 0.0f };   ///< 조건이 이어서 참이었던 초
        uint8     _bWasTrue{ SW_FALSE };  ///< 지난 체류에서 조건이 참이었다
        uint8     _bFired{ SW_FALSE };    ///< 이번 참 구간에 전환 할 일을 했다
        uint8     _bRejected{ SW_FALSE }; ///< 이번 체류에 처리기가 틀린 값으로 할 일을 거절했다(오류를 한 번만 남긴다)
        uint8     _reserved{ 0 };

        /**
         * @brief 주기 하나를 한 프레임 돌립니다. 이번 프레임에 주기가 끝났으면 @p interval( 초 ) 로 다시 걸고 true 입니다.
         * @details 주기 길이는 대상 문맥의 식이라 끝난 프레임에만 계산한다(`Countdown::updateRepeat` 는 길이를 먼저 받는다). 0 이하면 매 프레임 한다.
         */
        template <typename TInterval>
        bool updatePeriod( float32 deltaTime, TInterval&& interval )
        {
            (void)_timer.update( GameSeconds{ deltaTime } );
            if ( _timer.isActive() )
                return false;
            const float32 seconds = interval();
            _timer.restart( Duration::fromSeconds( seconds > 0.0f ? seconds : 0.0f ) ); // 늦음은 다음 주기에서 빼고, 밀린 주기는 따라잡지 않는다
            return true;
        }
    };

    /**
     * @class IZoneBehavior
     * @brief 모듈 종류 하나의 처리기입니다. 정적 객체 하나가 `SW_GAME_ZONE_BEHAVIOR` 로 오르고, 상태는 갖지 않습니다(대상마다의 기억은 `ZoneBehaviorMemory`).
     */
    class SW_GAME_API IZoneBehavior
    {
    public:
        /** @brief 처리기가 선언하는 매개변수 하나입니다. 기본값이 nullptr 이면 필수입니다. 열거 칸은 `makeEnum` 으로 만든다. */
        struct ParamInfo
        {
            const utf8*   _pName{ nullptr };
            ZoneParamType _type{ ZoneParamType::Number };
            const utf8*   _pDefault{ nullptr };
            const EnumInfo* ( *_pFindEnum )(){ nullptr }; ///< Enum — 그 열거형의 `EnumNameCache::findEnumInfo<E>`

            /** @brief 열거형 @p E 의 칸입니다. 기본값도 열거자라 철자가 코드와 어긋나지 않는다(언리얼 `UPROPERTY` 열거 칸 · Godot `PROPERTY_HINT_ENUM` 자리). */
            template <typename E>
            static ParamInfo makeEnum( const utf8* pName, E defaultValue )
            {
                return ParamInfo{ pName, ZoneParamType::Enum, EnumNameCache::getEnumName( defaultValue ), &EnumNameCache::findEnumInfo<E> };
            }
        };

        /** @brief 처리기 사건 하나의 문맥입니다. 대상 역할을 푼 대상마다 하나입니다. */
        struct EventContext
        {
            const ZoneCompiledBehavior* _pModule{ nullptr };
            ZoneBehaviorMemory*         _pMemory{ nullptr };
            GameObject*                 _pTarget{ nullptr };   ///< 역할을 푼 대상
            GameObject*                 _pOccupant{ nullptr }; ///< 들어온 개체(이탈에서 이미 사라졌으면 nullptr)
            GameObjectManager*          _pManager{ nullptr };
            const ZoneSample*           _pSample{ nullptr };
            GameplayContext             _world{};                   ///< 위치 값 · 대상 태그 · 플래그 · 블랙보드 · 출처 · 대상 · 값 칸
            uint8                       _bConditionTrue{ SW_TRUE }; ///< 모듈 조건(`_condition`)이 이 대상에 참이다

            /** @brief 경우 목록이 있으면 처음 맞는 경우의 동작을, 없으면 @p listDefault 를 부릅니다. */
            void runFirstMatchingCase( const vector<GameActionCall>& listDefault ) const;

        private:
            /** @brief 동작 목록을 이 문맥으로 부릅니다(대상 · 출처 · 값 칸이 든다). */
            void invoke( const vector<GameActionCall>& listCall ) const;
        };

        static constexpr const utf8* kEntryType = "ZoneBehavior";

        virtual ~IZoneBehavior() = default;

        const utf8* getEntryName() const { return getTypeName(); }
        /** @brief 종류 이름 → 처리기 목록입니다(GameFramework 이미지의 함수 정적). */
        static LockedRegistrationList<const IZoneBehavior>& getEntries();

        /** @brief 데이터가 적는 종류 이름입니다(`_type`). */
        virtual const utf8* getTypeName() const = 0;
        /** @brief 매개변수 표입니다. */
        virtual void collectParamInfo( vector<ParamInfo>& outListInfo ) const = 0;
        /**
         * @brief 이 종류의 효과를 어느 월드가 판정하는지입니다(`GameplayAuthority`). 순수 가상이라 새 종류가 고르지 않으면 컴파일되지 않는다(기본값이 없다 — "월드마다 판정" 을 모르고 물려받지 않게).
         * @details 겹침 · 대상 기록은 모든 월드가 같이 하고, 처리기 사건(시작 · 진입 · 체류 · 이탈)만 이 값으로 거른다(`ZoneTracker`) — 언리얼은 오버랩이 양쪽에서 나고 게임 로직이 `HasAuthority()` 뒤에서 돈다.
         *          게임 상태를 바꾸는 효과(피해 · 버프 · 이펙트 · AI 판단 · 내비 비용)는 Server, 월드마다 같이 도는 보이는 일 · 이동 시뮬레이션(표면 겉모습 · 물리 필드)은 Local 이다.
         */
        virtual GameplayAuthority getAuthority() const = 0;
        /** @brief 표 밖의 수치 칸을 동작 값으로 받으면 true 입니다(할 일 모듈). 아니면 모르는 이름은 오류다. */
        virtual bool supportsActionParams() const { return false; }
        /** @brief 경우 목록을 받으면 true 입니다. */
        virtual bool supportsCaseList() const { return false; }
        /** @brief 읽은 모듈의 칸 사이 규칙(값 범위 · 칸끼리의 조건)을 봅니다. 열거 칸의 이름은 읽을 때 이미 봤다(`ParamInfo::makeEnum`). 틀리면 까닭을 오류 로그로 남기고 false 입니다(로드 실패). */
        virtual bool validateModule( const ZoneCompiledBehavior& /*module*/, string_view /*sourceName*/ ) const
        {
            return true;
        }

        /** @brief 입력(볼륨 · 표면)이 시작할 때 한 번입니다(대상과 상관없는 일 — 내비 비용). */
        virtual void onSourceBegin( GameObjectManager& /*manager*/, const ZoneCompiledBehavior& /*module*/ ) const
        {
        }
        /** @brief 대상이 들어왔습니다. */
        virtual void onEnter( EventContext& /*context*/ ) const {}
        /** @brief 대상이 안에 있는 동안 프레임마다입니다(게임 초 @p deltaTime). */
        virtual void onStay( EventContext& /*context*/, float32 /*deltaTime*/ ) const
        {
        }
        /** @brief 대상이 나갔습니다(입력이 끝나도 남은 대상마다 불린다). */
        virtual void onExit( EventContext& /*context*/ ) const {}
        /**
         * @brief 볼륨이 거는 힘을 대상 없이 읽어 이펙트 · 천이 볼 힘장으로 @p outListForce 에 더합니다. @p volume 은 자리 · 크기 · 모양만 채운 틀입니다.
         * @details 대상 속성 · 태그를 읽는 식은 값이 없어 칸의 기본값이 됩니다(바디는 지역이 대상마다 직접 주므로 영향이 없다).
         */
        virtual void appendForceField( const ZoneCompiledBehavior& /*module*/, const shadermath::VFXForceField& /*volume*/, vector<shadermath::VFXForceField>& /*outListForce*/ ) const
        {
        }
    };

    /** @brief 종류 이름 → 처리기 표입니다. */
    using ZoneBehaviorRegistry = NamedEntryRegistry<IZoneBehavior>;

    /** @brief `SW_GAME_ZONE_BEHAVIOR` 이 두는 정적 등록자입니다. */
    SW_DEFINE_NAMED_ENTRY_AUTO_REGISTER( ZoneBehaviorAutoRegister, IZoneBehavior );
} // namespace sw

/**
 * @brief 처리기 @p TProcessor(기본 생성자 · `IZoneBehavior` 파생)를 그 .cpp 에서 등록합니다(`namespace sw` 안, 파일 범위).
 * @param varName 파일 안에서 유일한 이름 조각
 */
#define SW_GAME_ZONE_BEHAVIOR( varName, TProcessor ) SW_STATIC_REGISTRATION( zoneModule, TProcessor, ::sw::ZoneBehaviorAutoRegister, varName, )
