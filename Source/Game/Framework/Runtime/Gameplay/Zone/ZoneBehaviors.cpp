/**
 * @file ZoneBehaviors.cpp
 * @brief 기본 모듈 종류(처리기) — 할 일(`Action`), 물리 필드(`PhysicsField`), NPC 판단 질의(`Blackboard`), 내비 비용(`NavArea`), 표면 채널(`SurfaceChannel`),
 *        표면 도장(`SurfaceStamp` — 변형 층의 파묻힘 테두리 · 깔때기 · 끌린 자국).
 * @details 처리기는 서로를 모른다. 가라앉음 · 감속 · 화상 · 버프 · 스킬 · 즉사 · 이동 · 규칙 신호는 모두 `Action` 의 동작(이펙트가 정본 — 스택 · 속성 · 태그)이고,
 *          무중력 · 부력 · 해류 · 당김 · 소용돌이 · 빙판은 `PhysicsField` 의 값이다. 외형 내리기 · 점프 탈출은 대상 쪽 반응 컴포넌트가 속성 · 태그만 읽어 한다
 *          (`SinkOffsetComponent` · `RemoveStacksOnJumpComponent` · `TagPostProcessComponent`). 새 효과는 처리기 하나를 더한다.
 */
#include "pch.h"

#include "Core/Container/EnumArray.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"

#include "Engine/World/Character/Fit/CharacterSurfaceState.h"
#include "Engine/World/Environment/Surface/SurfaceDeformSubsystem.h"
#include "Engine/World/Environment/Surface/SurfaceStampDef.h"
#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Physics/PhysicsFieldSample.h"

#include "Game/Framework/Runtime/Base/Trigger/TriggerComponent.h"
#include "Game/Framework/Runtime/Character/AI/Blackboard.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Needs/NeedsComponent.h"
#include "Game/Framework/Runtime/Gameplay/Zone/IZoneBehavior.h"
#include "Game/Framework/Runtime/Gameplay/Zone/ZoneCompiledBehavior.h"

#include "shared/effects/vfx_module_math.hlsli"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 할 일 모듈(`Action`)이 동작을 부르는 사건입니다(칸 `on`). */
    ENUM()
    enum class ZoneActionEvent : uint8
    {
        Enter = 0, ///< 들어온 순간
        Stay,      ///< 머무는 동안 `interval` 초마다(0 = 매 프레임)
        Exit,      ///< 나가는 순간
        Became,    ///< 조건이 `delay` 초 이어서 참이 된 순간 한 번
        Lost,      ///< 참이던 조건이 거짓이 되거나 나가는 순간 한 번
    };

    /** @brief 물리 필드 모듈(`PhysicsField`)의 방향 종류입니다(칸 `direction`). */
    ENUM()
    enum class ZoneFieldDirection : uint8
    {
        Uniform = 0, ///< 축(`axis`) 한 방향
        ToCenter,    ///< 당김 중심으로(수평)
        Swirl,       ///< 중심 둘레의 접선(위에서 보면 시계 반대)
        Flow,        ///< 대상 자리의 흐름 방향
        Count,
    };

    /** @brief 지역이 정하는 중력의 위 방향입니다. */
    ENUM()
    enum class ZoneGravityUp : uint8
    {
        Scene = 0,  ///< 장면 중력 그대로(월드 위)
        FromCenter, ///< 지역 중심에서 바깥 — 행성 · 둥근 지형. 캐릭터 · 강체가 중심 쪽으로 떨어지고 표면을 걷는다
    };

    /** @brief 표면 도장 모듈(`SurfaceStamp`)이 찍는 자리입니다(칸 `at`). */
    ENUM()
    enum class ZoneStampAnchor : uint8
    {
        Target = 0, ///< 대상의 발
        Center,     ///< 당김 중심
    };

    namespace
    {
        /** @brief 방향 종류 하나의 대상 자리 방향과, 이펙트 힘장에 싣는 방향 값입니다. */
        struct ZoneFieldDirectionRow
        {
            float3 ( *_pComputeDirection )( const float3& axisDirection, const float3& inward, const float3& flowDirection );
            uint32 _fieldDirection;
            bool   _bForceField; ///< 힘장 하나로 실을 수 있다(흐름 선은 점마다 방향이 달라 싣지 않는다)
            bool   _bFieldAxis;  ///< 힘장에 축을 싣는다
        };

        /** @brief 방향 종류마다의 구현이 놓이는 자리입니다. 여기의 값은 종류가 적지 않으면 쓰는 기본값이다. */
        struct ZoneFieldDirectionOps
        {
            static constexpr uint32 kFieldDirection = SW_VFX_FIELD_DIRECTION_UNIFORM;
            static constexpr bool   kForceField     = true;
            static constexpr bool   kFieldAxis      = false;

            /** @brief 종류 하나의 구현입니다. 종류를 더하면 열거자와 이 특수화 하나다. */
            template <ZoneFieldDirection kDirection>
            struct Of;
        };

        template <>
        struct ZoneFieldDirectionOps::Of<ZoneFieldDirection::Uniform> : ZoneFieldDirectionOps
        {
            static constexpr bool kFieldAxis = true;

            static float3 computeDirection( const float3& axisDirection, const float3&, const float3& ) { return axisDirection; }
        };

        template <>
        struct ZoneFieldDirectionOps::Of<ZoneFieldDirection::ToCenter> : ZoneFieldDirectionOps
        {
            static constexpr uint32 kFieldDirection = SW_VFX_FIELD_DIRECTION_TO_CENTER;

            static float3 computeDirection( const float3&, const float3& inward, const float3& ) { return inward; }
        };

        template <>
        struct ZoneFieldDirectionOps::Of<ZoneFieldDirection::Swirl> : ZoneFieldDirectionOps
        {
            static constexpr uint32 kFieldDirection = SW_VFX_FIELD_DIRECTION_SWIRL;

            /** @brief 위 축 둘레의 접선입니다(위에서 보면 시계 반대). */
            static float3 computeDirection( const float3&, const float3& inward, const float3& ) { return float3{ inward._z, 0.0f, -inward._x }; }
        };

        template <>
        struct ZoneFieldDirectionOps::Of<ZoneFieldDirection::Flow> : ZoneFieldDirectionOps
        {
            // shortcut: 흐름 선(강)은 힘장 하나로 못 싣는다, 강물을 타는 이펙트가 필요하면 선분마다 상자 힘장으로
            static constexpr bool kForceField = false;

            static float3 computeDirection( const float3&, const float3&, const float3& flowDirection ) { return flowDirection; }
        };

        constexpr EnumArray<ZoneFieldDirection, ZoneFieldDirectionRow> kArrZoneFieldDirectionRow = EnumArray<ZoneFieldDirection, ZoneFieldDirectionRow>::makeEach( []( auto key )
        {
            using Impl = ZoneFieldDirectionOps::Of<decltype( key )::value>;
            return ZoneFieldDirectionRow{ &Impl::computeDirection, Impl::kFieldDirection, Impl::kForceField, Impl::kFieldAxis };
        } );

        /** @brief 수치 칸 @p slot 의 식이 문맥(대상 속성 · 위치 값 · 플래그)을 읽으면 true 입니다 — 수만 든 식은 읽을 때 값이 정해진다. */
        bool usesZoneContext( const ZoneCompiledBehavior& module, uint32 slot )
        {
            return module.getParam( slot ).usesContext();
        }

        /**
         * @brief 할 일입니다 — 사건(진입 · 체류 주기 · 이탈 · 조건이 참이 됨 · 거짓이 됨)마다 동작 목록이나 첫 맞는 경우의 동작을 부릅니다.
         * @details `on="Became"` 은 조건이 `delay` 초 이어서 참이면 한 번(사구 중심 2 초 → 삼켜짐), `Lost` 는 참이던 조건이 거짓이 되거나 나갈 때 한 번(끌려감 해제)이다.
         *          표 밖의 수치 칸은 동작이 이름으로 읽는 값이다(`value=damage` 의 `damage="20 * (1 - zoneAttribute(Target, FireResist))"`).
         */
        class ZoneActionBehavior final : public IZoneBehavior
        {
        public:
            const utf8*       getTypeName() const override { return "Action"; }
            GameplayAuthority getAuthority() const override { return GameplayAuthority::Server; } // 이펙트 · 피해 · 스킬 · 즉사 · 규칙 신호는 게임 상태다 — 서버가 걸고 복제로 보낸다(클라이언트가 따로 걸면 두 번 걸린다)
            void              collectParamInfo( vector<IZoneBehavior::ParamInfo>& outListInfo ) const override
            {
                outListInfo.resize( SlotCount );
                outListInfo[On]       = IZoneBehavior::ParamInfo::makeEnum( "on", ZoneActionEvent::Enter );
                outListInfo[Interval] = IZoneBehavior::ParamInfo{ "interval", ZoneParamType::Number, "0" };
                outListInfo[Delay]    = IZoneBehavior::ParamInfo{ "delay", ZoneParamType::Number, "0" };
                outListInfo[Do]       = IZoneBehavior::ParamInfo{ "do", ZoneParamType::Actions, "" };
            }
            bool supportsActionParams() const override { return true; }
            bool supportsCaseList() const override { return true; }

            void onEnter( IZoneBehavior::EventContext& context ) const override
            {
                context._pMemory->_timer.clear(); // 체류 주기는 들어온 프레임에 한 번 하고 시작한다
                if ( readOn( context ) == ZoneActionEvent::Enter && context._bConditionTrue == SW_TRUE )
                    run( context );
            }

            void onStay( IZoneBehavior::EventContext& context, float32 deltaTime ) const override
            {
                const ZoneActionEvent on     = readOn( context );
                ZoneBehaviorMemory&   memory = *context._pMemory;
                if ( on == ZoneActionEvent::Stay )
                {
                    const bool bPeriodEnded = memory.updatePeriod( deltaTime, [&context]
                    { return context._pModule->evaluateNumber( Interval, context._world ); } );
                    if ( bPeriodEnded == false )
                        return;
                    if ( context._bConditionTrue == SW_TRUE )
                        run( context );
                    return;
                }
                if ( on == ZoneActionEvent::Became )
                {
                    if ( context._bConditionTrue == SW_FALSE )
                    {
                        memory._heldSeconds = 0.0f;
                        memory._bFired      = SW_FALSE;
                        return;
                    }
                    memory._heldSeconds += deltaTime;
                    const float32 delay = context._pModule->evaluateNumber( Delay, context._world );
                    if ( memory._bFired == SW_FALSE && memory._heldSeconds >= delay )
                    {
                        memory._bFired = SW_TRUE;
                        run( context );
                    }
                    return;
                }
                if ( on == ZoneActionEvent::Lost )
                {
                    if ( context._bConditionTrue == SW_TRUE )
                    {
                        memory._bWasTrue = SW_TRUE;
                        return;
                    }
                    if ( memory._bWasTrue == SW_TRUE )
                    {
                        memory._bWasTrue = SW_FALSE;
                        run( context );
                    }
                }
            }

            void onExit( IZoneBehavior::EventContext& context ) const override
            {
                const ZoneActionEvent on = readOn( context );
                // 나가는 순간도 참 구간의 끝이다 — `Lost` 는 참이었으면 한 번 한다(다시 나오는 순간 해제).
                const bool bLost       = on == ZoneActionEvent::Lost && context._pMemory->_bWasTrue == SW_TRUE;
                const bool bExitedTrue = on == ZoneActionEvent::Exit && context._bConditionTrue == SW_TRUE;
                if ( bExitedTrue || bLost )
                    run( context );
                context._pMemory->_bWasTrue = SW_FALSE;
            }

        private:
            /** @brief `collectParamInfo` 표의 칸 번호입니다(`ZoneCompiledBehavior::getParam`). */
            ENUM()
            enum Slot : uint32
            {
                On = 0,
                Interval,
                Delay,
                Do,
                SlotCount,
            };

            static ZoneActionEvent readOn( const IZoneBehavior::EventContext& context ) { return context._pModule->getEnum<ZoneActionEvent>( On ); }
            static void            run( const IZoneBehavior::EventContext& context ) { context.runFirstMatchingCase( context._pModule->getActions( Do ) ); }
        };

        /**
         * @brief 물리 필드입니다 — 안의 모든 물리 바디(캐릭터 · 상자 · 파편)에 중력 배율 · 가속 · 흐름 · 유체 저항 · 부력 · 접지를 줍니다.
         * @details 방향 종류(균일 · 중심으로 당김 · 회전 · 흐름) × 세기(위치 값의 식 — 곡선)다. 소용돌이 · 블랙홀 · 강물은 방향 종류와 식만 다르다.
         *          물체마다 뜨고 가라앉음은 바디 쪽 밀도가 정한다(유체 밀도 > 바디 밀도면 뜬다 — 나무 상자는 뜨고 돌은 가라앉는다).
         */
        class ZonePhysicsFieldBehavior final : public IZoneBehavior
        {
        public:
            const utf8*       getTypeName() const override { return "PhysicsField"; }
            GameplayAuthority getAuthority() const override { return GameplayAuthority::Local; } // 이동 시뮬레이션이다 — 바디를 모는 월드마다 같은 힘을 받는다(언리얼 `APhysicsVolume` 은 서버와 조종 클라이언트의 이동 컴포넌트가 함께 읽는다)
            void              collectParamInfo( vector<IZoneBehavior::ParamInfo>& outListInfo ) const override
            {
                outListInfo.resize( SlotCount );
                outListInfo[Direction]    = IZoneBehavior::ParamInfo::makeEnum( "direction", ZoneFieldDirection::Uniform );
                outListInfo[Axis]         = IZoneBehavior::ParamInfo{ "axis", ZoneParamType::Vector, "0,0,0" };
                outListInfo[Strength]     = IZoneBehavior::ParamInfo{ "strength", ZoneParamType::Number, "0" };
                outListInfo[FlowSpeed]    = IZoneBehavior::ParamInfo{ "flowSpeed", ZoneParamType::Number, "0" };
                outListInfo[GravityScale] = IZoneBehavior::ParamInfo{ "gravityScale", ZoneParamType::Number, "1" };
                outListInfo[Drag]         = IZoneBehavior::ParamInfo{ "drag", ZoneParamType::Number, "0" };
                outListInfo[FluidDensity] = IZoneBehavior::ParamInfo{ "fluidDensity", ZoneParamType::Number, "0" };
                outListInfo[Friction]     = IZoneBehavior::ParamInfo{ "friction", ZoneParamType::Number, "1" };
                outListInfo[Up]           = IZoneBehavior::ParamInfo::makeEnum( "up", ZoneGravityUp::Scene );
            }
            void onStay( IZoneBehavior::EventContext& context, float32 /*deltaTime*/ ) const override
            {
                if ( context._bConditionTrue == SW_FALSE )
                    return;
                const ZoneCompiledBehavior& module = *context._pModule;
                const GameplayContext&      world  = context._world;
                const float3                dir    = computeDirection( module, *context._pSample );
                PhysicsFieldSample          field;
                field._acceleration = dir * module.evaluateNumber( Strength, world );
                field._flowVelocity = dir * module.evaluateNumber( FlowSpeed, world );
                field._gravityScale = module.evaluateNumber( GravityScale, world );
                field._drag         = MathUtil::max( 0.0f, module.evaluateNumber( Drag, world ) );
                field._fluidDensity = MathUtil::max( 0.0f, module.evaluateNumber( FluidDensity, world ) );
                field._friction     = MathUtil::saturate( module.evaluateNumber( Friction, world ) );
                field._immersion    = context._pSample->_immersion;
                if ( module.getEnum<ZoneGravityUp>( Up ) == ZoneGravityUp::FromCenter )
                    field._gravityUp = ( context._pSample->_position - context._pSample->_center ).normalized(); // 중심에 있으면 0 = 장면 중력
                if ( CharacterControllerComponent* pController = context._pTarget->getComponent<CharacterControllerComponent>() )
                    pController->applyPhysicsField( field );
                if ( RigidBodyComponent* pBody = context._pTarget->getComponent<RigidBodyComponent>() )
                    pBody->applyPhysicsField( field );
            }

            void appendForceField( const ZoneCompiledBehavior& module, const shadermath::VFXForceField& volume, vector<shadermath::VFXForceField>& outListForce ) const override
            {
                const ZoneFieldDirectionRow& row = kArrZoneFieldDirectionRow[module.getEnum<ZoneFieldDirection>( Direction )];
                if ( row._bForceField == false )
                    return;
                shadermath::VFXForceField field = volume;
                field._direction                = row._fieldDirection;
                if ( row._bFieldAxis )
                    field._axis = computeAxisDirection( module );

                // 세기 식은 깊이 0 · 0.5 · 1 에서 읽어 표본으로 싣는다. 조건이 거짓인 깊이는 0 이다.
                float32 arrStrength[kFieldSampleCount]{};
                float32 arrFlow[kFieldSampleCount]{};
                field._gravityScale = 1.0f;
                field._drag         = 0.0f;
                for ( uint32 i = 0; i < kFieldSampleCount; ++i )
                {
                    ZoneSample sample{};
                    sample._position         = volume._center;
                    sample._center           = volume._center;
                    sample._zoneDepth01      = static_cast<float32>( i ) / static_cast<float32>( kFieldSampleCount - 1 );
                    sample._distanceToCenter = ( 1.0f - sample._zoneDepth01 ) * volume._halfExtents._x;
                    sample._immersion        = 1.0f;
                    sample._contactNormalUp  = 1.0f;
                    GameplayContext context{};
                    context.set<ZoneSampleContextKey>( &sample );
                    if ( module._condition.evaluate( context ) == false )
                        continue;
                    arrStrength[i] = module.evaluateNumber( Strength, context );
                    arrFlow[i]     = module.evaluateNumber( FlowSpeed, context );
                    if ( i == kFieldSampleCount / 2 )
                    {
                        field._gravityScale = module.evaluateNumber( GravityScale, context );
                        field._drag         = MathUtil::max( 0.0f, module.evaluateNumber( Drag, context ) );
                    }
                }
                field._strength = float3{ arrStrength[0], arrStrength[1], arrStrength[2] };
                field._flow     = float3{ arrFlow[0], arrFlow[1], arrFlow[2] };

                const bool bPushes        = arrStrength[0] != 0.0f || arrStrength[1] != 0.0f || arrStrength[2] != 0.0f;
                const bool bChangesMotion = field._drag > 0.0f || field._gravityScale != 1.0f;
                if ( bPushes || bChangesMotion )
                    outListForce.push_back( field );
            }

        private:
            static constexpr uint32 kFieldSampleCount = 3; ///< 힘장 표본의 깊이 수(`VFXForceField::_strength` 의 x · y · z)

            /** @brief `collectParamInfo` 표의 칸 번호입니다(`ZoneCompiledBehavior::getParam`). */
            ENUM()
            enum Slot : uint32
            {
                Direction = 0,
                Axis,
                Strength,
                FlowSpeed,
                GravityScale,
                Drag,
                FluidDensity,
                Friction,
                Up,
                SlotCount,
            };

            /** @brief 대상 자리의 방향(단위)입니다. 정할 수 없으면(중심 위 · 축 0 · 흐름 없음) 0 입니다. */
            static float3 computeDirection( const ZoneCompiledBehavior& module, const ZoneSample& sample )
            {
                float3 toCenter                       = sample._center - sample._position;
                toCenter._y                           = 0.0f;
                const float32                distance = toCenter.getLength();
                const float3                 inward   = distance > kMinDistance ? toCenter * ( 1.0f / distance ) : float3{};
                const ZoneFieldDirectionRow& row      = kArrZoneFieldDirectionRow[module.getEnum<ZoneFieldDirection>( Direction )];
                return row._pComputeDirection( computeAxisDirection( module ), inward, sample._flowDirection );
            }

            static float3 computeAxisDirection( const ZoneCompiledBehavior& module )
            {
                const float3  axis   = module.getVector( Axis );
                const float32 length = axis.getLength();
                return length > 0.0f ? axis * ( 1.0f / length ) : float3{};
            }

            static constexpr float32 kMinDistance = 0.01f; ///< 중심에서 이보다 가까우면 당길 방향이 없다
        };

        /**
         * @brief 몸의 환경 값입니다 — 안에 있는 동안 대상 `NeedsComponent` 의 입력(`underwater` · `cold` …)에 값을 두고, 나가면 0 으로 돌립니다(물속 · 모닥불 · 추위 · 방사능).
         */
        class ZoneNeedsEnvironmentBehavior final : public IZoneBehavior
        {
        public:
            const utf8*       getTypeName() const override { return "NeedsEnvironment"; }
            GameplayAuthority getAuthority() const override { return GameplayAuthority::Server; } // 몸 상태는 게임 상태다
            void              collectParamInfo( vector<IZoneBehavior::ParamInfo>& outListInfo ) const override
            {
                outListInfo.resize( SlotCount );
                outListInfo[Key]   = IZoneBehavior::ParamInfo{ "key", ZoneParamType::Text, nullptr };
                outListInfo[Value] = IZoneBehavior::ParamInfo{ "value", ZoneParamType::Number, "1" };
            }

            // shortcut: 같은 입력의 지역 둘에서 하나를 나가면 한 프레임 0 이 된다(남은 지역이 다음 프레임에 다시 쓴다). 그 한 프레임이 문제면 출처별 합산으로 바꾼다.
            void onStay( IZoneBehavior::EventContext& context, float32 /*deltaTime*/ ) const override
            {
                const bool bOn = context._bConditionTrue == SW_TRUE;
                write( context, bOn ? context._pModule->evaluateNumber( Value, context._world ) : 0.0f );
            }

            void onExit( IZoneBehavior::EventContext& context ) const override { write( context, 0.0f ); }

        private:
            /** @brief `collectParamInfo` 표의 칸 번호입니다(`ZoneCompiledBehavior::getParam`). */
            ENUM()
            enum Slot : uint32
            {
                Key = 0,
                Value,
                SlotCount,
            };

            static void write( const IZoneBehavior::EventContext& context, float32 value )
            {
                NeedsComponent* const pNeeds = context._pTarget != nullptr ? context._pTarget->getComponent<NeedsComponent>() : nullptr;
                if ( pNeeds != nullptr ) // 몸 상태가 없는 대상(물체)은 할 일이 없다
                    pNeeds->setEnvironment( context._pModule->getTextName( Key ), value );
            }
        };

        /**
         * @brief NPC 의 판단 질의입니다 — 안에 있는 동안 대상 AI 의 블랙보드 키에 값을 두고, 나가면 지웁니다. 행동 트리 · 스케줄이 "지금 어느 지역 · 무엇을 받나" 를 이 키로 읽는다.
         */
        class ZoneBlackboardBehavior final : public IZoneBehavior
        {
        public:
            const utf8*       getTypeName() const override { return "Blackboard"; }
            GameplayAuthority getAuthority() const override { return GameplayAuthority::Server; } // AI 판단은 서버가 돈다(클라이언트에는 AI 가 돌지 않는다)
            void              collectParamInfo( vector<IZoneBehavior::ParamInfo>& outListInfo ) const override
            {
                outListInfo.resize( SlotCount );
                outListInfo[Key]   = IZoneBehavior::ParamInfo{ "key", ZoneParamType::Text, nullptr };
                outListInfo[Value] = IZoneBehavior::ParamInfo{ "value", ZoneParamType::Number, "1" };
            }

            void onStay( IZoneBehavior::EventContext& context, float32 /*deltaTime*/ ) const override
            {
                Blackboard* const pBoard = context._world.find<BlackboardWriteContextKey>();
                if ( pBoard == nullptr )
                    return; // AI 가 없는 대상(플레이어 · 물체)은 할 일이 없다
                const hashed_string& key = context._pModule->getTextName( Key );
                if ( isListened( *pBoard, key ) == false )
                    return;
                if ( context._bConditionTrue == SW_TRUE )
                    (void)pBoard->setNumberByName( key, context._pModule->evaluateNumber( Value, context._world ) ); // 수치 키가 아니면 오류를 남긴다
                else
                    (void)pBoard->clearByName( key );
            }

            void onExit( IZoneBehavior::EventContext& context ) const override
            {
                Blackboard* const    pBoard = context._world.find<BlackboardWriteContextKey>();
                const hashed_string& key    = context._pModule->getTextName( Key );
                if ( pBoard != nullptr && isListened( *pBoard, key ) )
                    (void)pBoard->clearByName( key );
            }

        private:
            /** @brief `collectParamInfo` 표의 칸 번호입니다(`ZoneCompiledBehavior::getParam`). */
            ENUM()
            enum Slot : uint32
            {
                Key = 0,
                Value,
                SlotCount,
            };

            /**
             * @brief 대상 AI 가 키 @p key 를 선언했으면 true 입니다. 지역은 들어온 모든 AI 에 같은 키를 알리고, 그 키를 읽는 AI 만 선언한다.
             * @details 지역을 읽을 때는 어느 AI 가 들어올지 몰라 대조할 수 없다. 언리얼 블랙보드도 에셋에 없는 키에 값을 두면 아무 일도 하지 않는다.
             */
            static bool isListened( const Blackboard& board, const hashed_string& key ) { return board.getDeclaredType( key ) != BlackboardValueType::None; }
        };

        /**
         * @brief 내비 비용입니다 — 에이전트 종류(행위자 종류)마다 이 지역의 내비 영역을 지나는 비용 · 통행 금지를 정합니다(일반 NPC 는 용암을 돌아가고 화염 정령은 지난다).
         * @details 영역 표시는 지역 아래 기하의 `NavMeshModifierComponent` 가 하고(베이크), 비용 · 금지는 이 모듈이 씬의 거름에 건다(`SceneNavigationSubsystem::setAgentAreaCost`).
         *          대상과 상관없는 일이라 입력이 시작할 때 한 번 한다.
         */
        class ZoneNavAreaBehavior final : public IZoneBehavior
        {
        public:
            const utf8*       getTypeName() const override { return "NavArea"; }
            GameplayAuthority getAuthority() const override { return GameplayAuthority::Server; } // 길 찾기는 서버의 AI 가 쓴다
            void              collectParamInfo( vector<IZoneBehavior::ParamInfo>& outListInfo ) const override
            {
                outListInfo.resize( SlotCount );
                outListInfo[Area]    = IZoneBehavior::ParamInfo{ "area", ZoneParamType::Text, nullptr };
                outListInfo[Agents]  = IZoneBehavior::ParamInfo{ "agents", ZoneParamType::Text, "" };
                outListInfo[Cost]    = IZoneBehavior::ParamInfo{ "cost", ZoneParamType::Number, "1" };
                outListInfo[Blocked] = IZoneBehavior::ParamInfo{ "blocked", ZoneParamType::Number, "0" };
            }
            bool validateModule( const ZoneCompiledBehavior& module, string_view sourceName ) const override
            {
                // 비용 · 막힘은 대상 없이 입력이 시작할 때 한 번 평가한다(`onSourceBegin`) — 문맥을 읽는 식은 값이 없어 늘 기본값이 된다.
                const bool bReadsTarget = usesZoneContext( module, Cost ) || usesZoneContext( module, Blocked );
                if ( bReadsTarget == false )
                    return true;
                SW_LOG_ERROR_ID( "Zone.NavAreaReadsTarget", "%#: NavArea 의 cost · blocked 는 대상 없이 한 번 정해진다 - 위치 값 · 속성 · 태그를 읽지 않는 수나 식으로 적는다", sourceName );
                return false;
            }

            void onSourceBegin( GameObjectManager& manager, const ZoneCompiledBehavior& module ) const override
            {
                const GameplayContext     empty;
                const hashed_string&      area     = module.getTextName( Area );
                const float32             cost     = module.evaluateNumber( Cost, empty );
                const bool                bBlocked = module.evaluateNumber( Blocked, empty ) != 0.0f;
                SceneNavigationSubsystem& nav      = manager.getSubsystem<SceneNavigationSubsystem>();
                const string&             agents   = module.getText( Agents );
                if ( agents.empty() )
                {
                    (void)nav.setAgentAreaCost( hashed_string{}, area, cost, bBlocked == false ); // 빈 이름은 기본 종류 — 모르는 영역은 내비가 알린다
                    return;
                }
                for ( const string_view agent : StringUtil::split( agents, ",", StringSplitParams{ true, true } ) )
                {
                    (void)nav.setAgentAreaCost( hashed_string( agent ), area, cost, bBlocked == false ); // 모르는 종류는 내비가 알린다
                }
            }

        private:
            /** @brief `collectParamInfo` 표의 칸 번호입니다(`ZoneCompiledBehavior::getParam`). */
            ENUM()
            enum Slot : uint32
            {
                Area = 0,
                Agents,
                Cost,
                Blocked,
                SlotCount,
            };
        };

        /** @brief 표면 채널입니다 — 안에 있는 동안 외형의 몸 표면 채널(젖음 · 진흙 · 그을음)을 초당 `rate` 만큼 올립니다(음수면 내린다). */
        class ZoneSurfaceChannelBehavior final : public IZoneBehavior
        {
        public:
            const utf8*       getTypeName() const override { return "SurfaceChannel"; }
            GameplayAuthority getAuthority() const override { return GameplayAuthority::Local; } // 젖음 · 진흙은 겉모습이다 — 월드마다 제 화면에 그린다(복제하지 않는다)
            void              collectParamInfo( vector<IZoneBehavior::ParamInfo>& outListInfo ) const override
            {
                outListInfo.resize( SlotCount );
                outListInfo[Channel] = IZoneBehavior::ParamInfo{ "channel", ZoneParamType::Text, nullptr };
                outListInfo[Rate]    = IZoneBehavior::ParamInfo{ "rate", ZoneParamType::Number, nullptr };
            }

            void onStay( IZoneBehavior::EventContext& context, float32 deltaTime ) const override
            {
                CharacterAppearanceComponent* const pAppearance = context._pTarget->getComponent<CharacterAppearanceComponent>();
                const bool                          bHasSurface = pAppearance != nullptr && pAppearance->surface().isActive();
                if ( context._bConditionTrue == SW_FALSE || bHasSurface == false )
                    return; // 표면 채널이 없는 대상(물체 · 외형을 끈 캐릭터)은 할 일이 없다
                const hashed_string&   channel = context._pModule->getTextName( Channel );
                const float32          amount  = context._pModule->evaluateNumber( Rate, context._world ) * deltaTime;
                CharacterSurfaceState& state   = pAppearance->surface().getState();
                if ( state.addAllRegionsValue( channel, amount ) == false )
                {
                    SW_LOG_ERROR_ONCE_ID( "Zone.SurfaceChannelUnknown", "Zone module '%#': surface channel '%#' is not in '%#' appearance channels", context._pModule->_name.c_str(), channel.c_str(),
                                          context._pTarget->getName().c_str() );
                }
            }

        private:
            /** @brief `collectParamInfo` 표의 칸 번호입니다(`ZoneCompiledBehavior::getParam`). */
            ENUM()
            enum Slot : uint32
            {
                Channel = 0,
                Rate,
                SlotCount,
            };
        };

        /**
         * @brief 표면 도장입니다 — 안에 있는 동안 표면 변형 층(`SurfaceDeformSubsystem`)에 도장을 찍습니다: 대상 둘레의 파묻힘 테두리, 중심의 빨려드는 깔때기, 끌린 자국.
         * @details 도장 칸(`shape` · `size` · `depth` · `rimHeight` · `rimWidth` · `fillSpeed` · `spinSpeed` · `armCount`)은 `SurfaceStampDef` 와 같고, 수치 칸은 식이라
         *          위치 값을 읽는다(`depth="0.12 * zoneDepth01"` — 안쪽일수록 깊은 깔때기). 자리는 `at`(대상 발 `Target` · 당김 중심 `Center`)이고 `interval` 초마다(0 = 매 프레임) 찍는다.
         *          매 프레임 다시 찍는 도장은 붙잡은 도장과 같다 — 머무는 동안 메워지지 않고, 나가면 자기 속도로 메워진다(처리기는 상태를 갖지 않아 핸들을 들지 않는다).
         *          깔때기 홈은 머문 시간 × `spinSpeed` 만큼 돈다. 충돌 · 내비는 고치지 않는다(보이는 것만). 눈 · 모래 차이는 프리셋의 칸이다(눈 깊고 느리게, 모래 얕고 빠르게).
         */
        class ZoneSurfaceStampBehavior final : public IZoneBehavior
        {
        public:
            const utf8*       getTypeName() const override { return "SurfaceStamp"; }
            GameplayAuthority getAuthority() const override { return GameplayAuthority::Local; } // 보이는 것만 고친다(충돌 · 내비 아님) — 월드마다 제 화면에 찍는다
            void              collectParamInfo( vector<IZoneBehavior::ParamInfo>& outListInfo ) const override
            {
                outListInfo.resize( SlotCount );
                outListInfo[Shape]     = IZoneBehavior::ParamInfo::makeEnum( "shape", SurfaceStampShape::Print );
                outListInfo[Size]      = IZoneBehavior::ParamInfo{ "size", ZoneParamType::Vector, nullptr };
                outListInfo[Depth]     = IZoneBehavior::ParamInfo{ "depth", ZoneParamType::Number, nullptr };
                outListInfo[RimHeight] = IZoneBehavior::ParamInfo{ "rimHeight", ZoneParamType::Number, "0" };
                outListInfo[RimWidth]  = IZoneBehavior::ParamInfo{ "rimWidth", ZoneParamType::Number, "0" };
                outListInfo[FillSpeed] = IZoneBehavior::ParamInfo{ "fillSpeed", ZoneParamType::Number, nullptr };
                outListInfo[SpinSpeed] = IZoneBehavior::ParamInfo{ "spinSpeed", ZoneParamType::Number, "0" };
                outListInfo[ArmCount]  = IZoneBehavior::ParamInfo{ "armCount", ZoneParamType::Number, "0" };
                outListInfo[At]        = IZoneBehavior::ParamInfo::makeEnum( "at", ZoneStampAnchor::Target );
                outListInfo[Interval]  = IZoneBehavior::ParamInfo{ "interval", ZoneParamType::Number, "0" };
            }
            bool validateModule( const ZoneCompiledBehavior& module, string_view sourceName ) const override
            {
                // 칸 사이 규칙(크기 · 메워지는 속도 · 테두리)은 규칙 칸이 수만 들었으면 읽을 때 본다. 문맥을 읽는 칸이 있으면 대상 없는 값(0)은 뜻이 없어
                // 찍을 때 그 대상의 값으로 본다(`onStay`) — 언리얼 데이터 검증이 정적 값만 보고 런타임 값은 쓰는 자리에서 거르는 것과 같다.
                if ( needsStampTimeCheck( module ) )
                    return true;
                return makeStamp( module, GameplayContext{} ).validate( sourceName, module._name.c_str() );
            }

            void onEnter( IZoneBehavior::EventContext& context ) const override { context._pMemory->_timer.clear(); } // 들어온 프레임에 찍고 시작한다

            void onStay( IZoneBehavior::EventContext& context, float32 deltaTime ) const override
            {
                if ( context._bConditionTrue == SW_FALSE )
                    return;
                ZoneBehaviorMemory&         memory = *context._pMemory;
                const ZoneCompiledBehavior& module = *context._pModule;
                if ( memory.updatePeriod( deltaTime, [&module, &context]
                { return module.evaluateNumber( Interval, context._world ); } ) == false )
                    return;
                if ( memory._bRejected == SW_TRUE )
                    return; // 이번 체류에 이미 틀린 도장이었다 — 오류를 프레임마다 되풀이하지 않는다(나갔다 들어오면 다시 본다)
                const SurfaceStampDef stamp = makeStamp( module, context._world );
                if ( needsStampTimeCheck( module ) && stamp.validate( "zone stamp", module._name.c_str() ) == false )
                {
                    memory._bRejected = SW_TRUE;
                    return;
                }
                const ZoneSample& sample    = *context._pSample;
                const bool        bAtCenter = module.getEnum<ZoneStampAnchor>( At ) == ZoneStampAnchor::Center;
                // 깔때기는 머문 시간만큼 홈을 돌리고, 나머지는 대상이 보는 쪽으로 눕힌다(끌린 자국 · 발 모양).
                float32 yaw = sample._timeInside * stamp._spinSpeed;
                if ( stamp._shape != SurfaceStampShape::Funnel )
                {
                    const SceneComponent* const pRoot = context._pTarget->getPrimarySceneComponent();
                    yaw                               = pRoot != nullptr ? pRoot->getLocalRotation()._y : 0.0f;
                }
                context._pManager->getSubsystem<SurfaceDeformSubsystem>().stamp( stamp, bAtCenter ? sample._center : sample._position, yaw );
            }

        private:
            /** @brief `collectParamInfo` 표의 칸 번호입니다(`ZoneCompiledBehavior::getParam`). */
            ENUM()
            enum Slot : uint32
            {
                Shape = 0,
                Size,
                Depth,
                RimHeight,
                RimWidth,
                FillSpeed,
                SpinSpeed,
                ArmCount,
                At,
                Interval,
                SlotCount,
            };

            /** @brief 칸 사이 규칙에 드는 칸(`SurfaceStampDef::validate` · `isSet`) 중 문맥을 읽는 것이 있으면 true 입니다 — 규칙을 찍을 때 본다. */
            static bool needsStampTimeCheck( const ZoneCompiledBehavior& module )
            {
                return usesZoneContext( module, Depth ) || usesZoneContext( module, FillSpeed ) || usesZoneContext( module, RimHeight ) ||
                       usesZoneContext( module, RimWidth );
            }

            /** @brief 모듈 칸을 @p world 로 평가한 도장입니다. */
            static SurfaceStampDef makeStamp( const ZoneCompiledBehavior& module, const GameplayContext& world )
            {
                const float3    size = module.getVector( Size );
                SurfaceStampDef stamp;
                stamp._shape     = module.getEnum<SurfaceStampShape>( Shape );
                stamp._size      = float2{ size._x, size._y };
                stamp._depth     = MathUtil::max( 0.0f, module.evaluateNumber( Depth, world ) );
                stamp._rimHeight = MathUtil::max( 0.0f, module.evaluateNumber( RimHeight, world ) );
                stamp._rimWidth  = MathUtil::max( 0.0f, module.evaluateNumber( RimWidth, world ) );
                stamp._fillSpeed = MathUtil::max( 0.0f, module.evaluateNumber( FillSpeed, world ) );
                stamp._spinSpeed = module.evaluateNumber( SpinSpeed, world );
                stamp._armCount  = static_cast<uint32>( MathUtil::clamp( module.evaluateNumber( ArmCount, world ), 0.0f, kMaxArmCount ) );
                return stamp;
            }

            static constexpr float32 kMaxArmCount = 16.0f; ///< 깔때기 홈 수 상한(`SurfaceStampDef::_armCount` 의 PROPERTY Max 와 같다)
        };
    } // namespace

    SW_STATIC_REGISTRATION( ZoneActionBehavior, Action, );
    SW_STATIC_REGISTRATION( ZonePhysicsFieldBehavior, PhysicsField, );
    SW_STATIC_REGISTRATION( ZoneBlackboardBehavior, Blackboard, );
    SW_STATIC_REGISTRATION( ZoneNeedsEnvironmentBehavior, NeedsEnvironment, );
    SW_STATIC_REGISTRATION( ZoneNavAreaBehavior, NavArea, );
    SW_STATIC_REGISTRATION( ZoneSurfaceChannelBehavior, SurfaceChannel, );
    SW_STATIC_REGISTRATION( ZoneSurfaceStampBehavior, SurfaceStamp, );
} // namespace sw

#include "ZoneBehaviors.cpp.gen.inl"
