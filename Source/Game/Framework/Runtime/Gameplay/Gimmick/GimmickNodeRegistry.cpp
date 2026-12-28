#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickNodeRegistry.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Audio/Interface/AudioPlayableAsset.h"
#include "Engine/Base/EngineConstants.h"
#include "Engine/Base/Module/ModuleSubsystemAutoRegister.h"
#include "Engine/Data/Asset/PrefabAssetType.h"
#include "Engine/Data/Curve/BlendCurve.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickSceneOps.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickState.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        /** @brief 내장 노드 종류입니다. 포트 번호는 종류를 만들 때 적은 이름의 순서와 같습니다. */
        struct GimmickNodeRegistryInternal
        {
            static constexpr float32 kFullTurnDegrees = 360.0f;

            static constexpr uint32 kMaxPortCount     = 32;
            static constexpr int32  kDelayCapacity    = 16;
            static constexpr int32  kDelayQueueStart  = 4;
            static constexpr int32  kMaxElevatorFloor = 8;
            static constexpr int32  kBackwardStep     = -1; ///< 왕복 작동기의 되돌아오는 방향
            /// @brief Spawner 의 maxCount(Reset 사이에 내는 수) · maxAlive(동시에 살려 두는 수)의 천장. 0 을 "무제한" 으로 두면 타이머에 묶인 스포너가 오브젝트를 끝없이 늘린다.
            static constexpr int32 kMaxSpawnerCount = 256;

            static GimmickParamInfo makeParam( const utf8* pName, const utf8* pDefault, GimmickParamType type = GimmickParamType::Number )
            {
                GimmickParamInfo paramInfo;
                paramInfo._name        = hashed_string( pName );
                paramInfo._defaultText = string( pDefault );
                paramInfo._type        = type;
                return paramInfo;
            }

            /** @brief 종류 @p type 의 에셋을 가리키는 매개변수입니다. 기본값은 비어 있다(가리키지 않음). */
            static GimmickParamInfo makeAssetParam( const utf8* pName, const AssetTypeDesc& type )
            {
                GimmickParamInfo paramInfo = makeParam( pName, "", GimmickParamType::Asset );
                paramInfo._pAssetType      = &type;
                return paramInfo;
            }

            static GimmickNodeType makeType( const utf8* pName, GimmickNodeCategory category, std::initializer_list<const utf8*> inputs,
                                             std::initializer_list<const utf8*> outputs, std::initializer_list<GimmickParamInfo> params, uint16 floatCount,
                                             uint16 intCount, GimmickNodeType::InitializeFunction pInitialize, GimmickNodeType::StepFunction pStep,
                                             GimmickNodeType::StepFunction pCommit = nullptr, GimmickNodeType::StateRangeFunction pIsStateInRange = nullptr )
            {
                GimmickNodeType type;
                type._name     = hashed_string( pName );
                type._category = category;
                for ( const utf8* pPort : inputs )
                {
                    type._inputs.push_back( hashed_string( pPort ) );
                }
                for ( const utf8* pPort : outputs )
                {
                    type._outputs.push_back( hashed_string( pPort ) );
                }
                type._paramList.assign( params.begin(), params.end() );
                type._floatStateCount = floatCount;
                type._intStateCount   = intCount;
                type._pInitialize     = pInitialize;
                type._pStep           = pStep;
                type._pCommit         = pCommit;
                type._pIsStateInRange = pIsStateInRange;
                return type;
            }

            /** @brief 종류 @p type 이 씬에서 @p scene 을 합니다. */
            static GimmickNodeType withScene( GimmickNodeType type, const GimmickSceneBinding& scene )
            {
                type._scene = scene;
                return type;
            }

            static bool isInRange( int32 value, int32 minValue, int32 maxValue ) { return minValue <= value && value <= maxValue; }

            template <typename E>
            static bool isEnumerator( int32 value )
            {
                return EnumNameCache::findEnumName( typeFullyQualifiedName<E>(), static_cast<int64>( value ) ) != nullptr;
            }

            static bool failParam( GimmickNodeContext& context, const utf8* pMessage )
            {
                if ( context._pError != nullptr )
                    *context._pError = pMessage;
                return false;
            }

            // ------------------------------------------------------------------------------
            // 트리거: 바깥이 `_triggerValue`(수준)와 `_triggerImpulse`(충격)를 넣는다
            // ------------------------------------------------------------------------------
            /** @brief Volume 은 인원 수를 읽는다. 출력은 Occupied, Empty, OnEnter, OnExit 이고, 매개변수는 minCount 이다. 상태 int[0] 은 지난 인원이다. */
            static void stepVolume( GimmickNodeContext& context )
            {
                const int32 count     = MathUtil::roundToInt<int32>( context._triggerValue );
                const int32 previous  = context._pIntState[0];
                const bool  bOccupied = count >= MathUtil::max( 1, MathUtil::roundToIntClamped<int32>( MathUtil::floor( context.getNumber( 0 ) ) ) ); // minCount 는 데이터 칸이다
                context.setOutput( 0, bOccupied );
                context.setOutput( 1, bOccupied == false );
                context.setOutput( 2, count > previous );
                context.setOutput( 3, count < previous );
                context._pIntState[0] = count;
            }

            /** @brief PressurePlate 는 무게를 읽는다. 출력은 Pressed, OnPress, OnRelease 이고, 매개변수는 threshold 와 latch 이다. 상태 int[0] 은 눌림 여부이다. */
            static void stepPressurePlate( GimmickNodeContext& context )
            {
                const bool bWasPressed = context._pIntState[0] != 0;
                const bool bLatch      = context.getNumber( 1 ) != 0.0f;
                const bool bPressed    = context._triggerValue >= context.getNumber( 0 ) || ( bLatch && bWasPressed );
                context.setOutput( 0, bPressed );
                context.setOutput( 1, bPressed && bWasPressed == false );
                context.setOutput( 2, bPressed == false && bWasPressed );
                context._pIntState[0] = bPressed ? 1 : 0;
            }

            /** @brief 켜짐 판정 @p bOn 을 네 출력(켬, 끔, 켜짐 펄스, 꺼짐 펄스)으로 냅니다. 상태 int[0] 은 지난 켜짐 여부이다. */
            static void setLevelOutputs( GimmickNodeContext& context, bool bOn )
            {
                const bool bWasOn = context._pIntState[0] != 0;
                context.setOutput( 0, bOn );
                context.setOutput( 1, bOn == false );
                context.setOutput( 2, bOn && bWasOn == false );
                context.setOutput( 3, bOn == false && bWasOn );
                context._pIntState[0] = bOn ? 1 : 0;
            }

            /** @brief Laser 와 Signal 은 값이 0.5 이상이면 켜진 것으로 본다. */
            static void stepBinaryTrigger( GimmickNodeContext& context ) { setLevelOutputs( context, context._triggerValue >= 0.5f ); }

            /** @brief Proximity 의 값은 가장 가까운 대상까지의 거리이다. 출력은 Near, Far, OnApproach, OnLeave 이고, 매개변수는 radius 이다. */
            static void stepProximity( GimmickNodeContext& context ) { setLevelOutputs( context, context._triggerValue <= context.getNumber( 0 ) ); }

            /** @brief Timer 의 입력은 Enable 과 Reset, 출력은 OnTick 과 Running, 매개변수는 interval, startEnabled, repeat 이다. 상태 int[0] 은 지난 스텝 수이고, int[1] 은 울렸는지 여부이다. */
            static void stepTimer( GimmickNodeContext& context )
            {
                if ( context.isRising( 1 ) )
                {
                    context._pIntState[0] = 0;
                    context._pIntState[1] = 0;
                }
                const bool bEnabled = context.isInputHigh( 0, context.getNumber( 1 ) != 0.0f );
                const bool bRepeat  = context.getNumber( 2 ) != 0.0f;
                const bool bCanRun  = bEnabled && ( bRepeat || context._pIntState[1] == 0 );
                bool       bTick    = false;
                if ( bCanRun )
                {
                    ++context._pIntState[0];
                    if ( context._pIntState[0] >= context.toSteps( context.getNumber( 0 ), 1 ) )
                    {
                        bTick                 = true;
                        context._pIntState[0] = 0;
                        context._pIntState[1] = 1;
                    }
                }
                context.setOutput( 0, bTick );
                context.setOutput( 1, bCanRun );
            }

            /**
             * @brief 쌓인 사건 @p inoutPending 하나를 출력 @p port 의 오름으로 냅니다. 지난 스텝에 켜져 있었으면 이번 스텝은 내림으로 두고 다음 스텝에 냅니다.
             * @details 사건 트리거(Interaction · Damage)가 함께 쓴다. 연속 스텝의 사건이 켜진 채로 이어지면 오름을 보는 노드(Sequence · Counter · Toggle)가 둘째를 놓친다.
             * @return 이번 스텝에 오름을 냈는지.
             */
            static bool emitPendingRise( GimmickNodeContext& context, int32& inoutPending, uint32 port )
            {
                const bool bRise = inoutPending > 0 && context.wasOutput( port ) == false;
                if ( bRise )
                    --inoutPending;
                context.setOutput( port, bRise );
                return bRise;
            }

            /// 쌓아 두는 사건 수의 상한입니다. 두 스텝에 하나씩 내므로 2048 스텝 치이고, 넘는 사건은 버린다(세이브에서 읽은 값에 더해도 int32 가 넘치지 않게).
            static constexpr int32 kMaxPendingRise = 1024;

            /** @brief 쌓인 사건 수 @p inoutPending 에 @p addedCount 를 더하되 `kMaxPendingRise` 에서 멈춥니다. 0 이하는 더하지 않는다. */
            static void addPendingRise( int32& inoutPending, const int64 addedCount )
            {
                const int64 total = int64{ inoutPending } + ( addedCount > 0 ? addedCount : 0 );
                inoutPending      = total < kMaxPendingRise ? static_cast<int32>( total ) : kMaxPendingRise;
            }

            /** @brief 사건 트리거(Damage · Interaction)의 정수 상태 범위입니다. int[0] 은 0 · 1, int[1] 은 쌓인 사건 수다. */
            static bool isEventStateInRange( const int32* pState ) { return isInRange( pState[0], 0, 1 ) && isInRange( pState[1], 0, kMaxPendingRise ); }

            /**
             * @brief Damage 의 충격은 이번 피해이다. 입력은 Reset, 출력은 OnDamaged 와 Broken, 매개변수는 threshold 와 health 이다. 상태 float[0] 은 누적 피해, int[0] 은 부서짐 여부, int[1] 은 아직 내지 않은 OnDamaged 수이다.
             * @details 한 스텝의 피해는 충격 하나로 합쳐 들어오므로 여러 번 맞아도 OnDamaged 오름은 하나다. 연속 스텝의 피해는 Interaction 처럼 int[1] 에 쌓았다가 내림 스텝 뒤에 낸다.
             *          누적 피해와 Broken 은 맞은 스텝에 바로 반영하고, Reset 은 쌓인 OnDamaged 도 지운다.
             */
            static void stepDamage( GimmickNodeContext& context )
            {
                if ( context.isRising( 0 ) )
                {
                    context._pFloatState[0] = 0.0f;
                    context._pIntState[0]   = 0;
                    context._pIntState[1]   = 0;
                }
                if ( context._triggerImpulse > 0.0f && context._triggerImpulse > context.getNumber( 0 ) )
                {
                    context._pFloatState[0] += context._triggerImpulse;
                    addPendingRise( context._pIntState[1], 1 );
                }
                const float32 health = context.getNumber( 1 );
                if ( health > 0.0f && context._pFloatState[0] >= health )
                    context._pIntState[0] = 1;
                static_cast<void>( emitPendingRise( context, context._pIntState[1], 0 ) );
                context.setOutput( 1, context._pIntState[0] != 0 );
            }

            /**
             * @brief Interaction 의 충격은 사용 횟수이다. 출력은 OnUsed 와 Toggled 이다. 상태 int[0] 은 뒤집힘 여부, int[1] 은 아직 내지 않은 사용 수이다.
             * @details 사용 하나가 OnUsed 오름 하나다(`emitPendingRise`). 한 스텝에 둘이 와도 둘로 센다. Toggled 는 OnUsed 가 오르는 스텝에 뒤집힌다.
             */
            static void stepInteraction( GimmickNodeContext& context )
            {
                addPendingRise( context._pIntState[1], MathUtil::roundToInt<int32>( context._triggerImpulse ) );
                if ( emitPendingRise( context, context._pIntState[1], 0 ) )
                    context._pIntState[0] ^= 1;
                context.setOutput( 1, context._pIntState[0] != 0 );
            }

            /** @brief Constant 의 출력 Out 은 value 가 0 이 아니면 참이다. */
            static void stepConstant( GimmickNodeContext& context ) { context.setOutput( 0, context.getNumber( 0 ) != 0.0f ); }

            // ------------------------------------------------------------------------------
            // 연산자
            // ------------------------------------------------------------------------------
            /** @brief And 는 연결된 입력이 모두 참이면 참이다. 연결된 입력이 없으면 거짓이다. */
            static void stepAnd( GimmickNodeContext& context )
            {
                const uint32 connected = context._connectedInputBits;
                context.setOutput( 0, connected != 0 && ( context._inputBits & connected ) == connected );
            }

            /** @brief Or 는 입력 하나라도 참이면 참이다. */
            static void stepOr( GimmickNodeContext& context ) { context.setOutput( 0, ( context._inputBits & context._connectedInputBits ) != 0 ); }

            /** @brief Xor 는 참인 입력이 홀수 개이면 참이다. */
            static void stepXor( GimmickNodeContext& context ) { context.setOutput( 0, ( MathUtil::countSetBits( context._inputBits & context._connectedInputBits ) & 1u ) != 0 ); }

            /** @brief Not 은 입력을 뒤집는다. */
            static void stepNot( GimmickNodeContext& context ) { context.setOutput( 0, context.isInput( 0 ) == false ); }

            [[nodiscard]] static bool initializeStartBit( GimmickNodeContext& context )
            {
                context._pIntState[0] = context.getNumber( 0 ) != 0.0f ? 1 : 0;
                context.setOutput( 0, context._pIntState[0] != 0 );
                return true;
            }

            /** @brief Toggle 은 In 이 오를 때마다 값을 뒤집고, Reset 이 오르면 처음 값으로 돌아간다. 매개변수는 start 이다. */
            static void stepToggle( GimmickNodeContext& context )
            {
                if ( context.isRising( 1 ) )
                    context._pIntState[0] = context.getNumber( 0 ) != 0.0f ? 1 : 0;
                else if ( context.isRising( 0 ) )
                    context._pIntState[0] ^= 1;
                context.setOutput( 0, context._pIntState[0] != 0 );
            }

            /** @brief Latch 는 Set 이면 참으로, Reset 이면 거짓으로 유지한다. 둘 다 켜지면 Reset 이 우선한다. 매개변수는 start 이다. */
            static void stepLatch( GimmickNodeContext& context )
            {
                if ( context.isInput( 1 ) )
                    context._pIntState[0] = 0;
                else if ( context.isInput( 0 ) )
                    context._pIntState[0] = 1;
                context.setOutput( 0, context._pIntState[0] != 0 );
            }

            /**
             * @brief Counter 는 Count 가 오르면 +1, Down 이 오르면 −1(0 아래로 내려가지 않음), Reset 이 오르면 0 으로 만든다. 출력은 Reached(target 이상), OnReached, OnFail 이다.
             * @details window 가 0 보다 크면 0 에서 처음 센 스텝을 포함해 그 시간 안에 target 에 닿아야 한다. 못 닿으면 수가 0 으로 돌아가고 OnFail 이 한 스텝 나온다(시간 안에 횃불을 다 켜는 퍼즐).
             *          상태 int[0] 은 수, int[1] 은 창의 남은 스텝이다.
             */
            static void stepCounter( GimmickNodeContext& context )
            {
                int32& count      = context._pIntState[0];
                int32& windowLeft = context._pIntState[1];
                if ( context.isRising( 2 ) )
                {
                    count      = 0;
                    windowLeft = 0;
                }
                if ( context.isRising( 0 ) )
                {
                    if ( count == 0 )
                        windowLeft = context.toSteps( context.getNumber( 1 ), 0 );
                    ++count;
                }
                if ( context.isRising( 1 ) )
                    count = MathUtil::max( 0, count - 1 );
                const bool bReached = count >= MathUtil::max( 1, static_cast<int32>( context.getNumber( 0 ) ) );
                bool       bFail    = false;
                if ( bReached )
                {
                    windowLeft = 0;
                }
                else if ( windowLeft > 0 )
                {
                    --windowLeft;
                    bFail = windowLeft == 0;
                    if ( bFail )
                        count = 0;
                }
                context.setOutput( 1, bReached && context.wasOutput( 0 ) == false );
                context.setOutput( 0, bReached );
                context.setOutput( 2, bFail );
            }

            [[nodiscard]] static bool initializeFlag( GimmickNodeContext& context )
            {
                return context.getFlag( 0 ).isValid() || failParam( context, "flag needs a game flag name" );
            }

            /** @brief Flag 의 출력 On 은 입력 In 그대로다. 회로를 돌리는 쪽이 On 이 바뀔 때 게임 플래그 `flag` 를 1 · 0 으로 쓴다(소스 엔진 env_global 자리). */
            static void stepFlag( GimmickNodeContext& context ) { context.setOutput( 0, context.isInput( 0 ) ); }

            /**
             * @brief Delay 는 입력의 변화(오름과 내림)를 seconds 만큼(스텝 수 기준) 뒤에 출력에 옮깁니다. 고리를 끊는 노드입니다.
             * @details 상태 int[0] 은 출력, [1] 은 마지막으로 받은 입력, [2] 는 대기 수, [3] 은 큐의 머리, [4..] 는 변화가 일어날 스텝(원형 큐)이다. 큐가 차면 마지막으로 받은
             *          변화를 지운다. 새 변화가 그것을 되돌리는 것이기 때문이다(변화는 항상 번갈아 온다). 그 결과 지연 창보다 짧은 펄스만 사라지고 수준은 어긋나지 않는다.
             */
            static void stepDelay( GimmickNodeContext& context )
            {
                int32* pState = context._pIntState;
                while ( pState[2] > 0 && static_cast<uint32>( pState[kDelayQueueStart + pState[3]] ) <= context._stepIndex )
                {
                    pState[0] ^= 1;
                    pState[3] = ( pState[3] + 1 ) % kDelayCapacity;
                    --pState[2];
                }
                context.setOutput( 0, pState[0] != 0 );
            }

            static void commitDelay( GimmickNodeContext& context )
            {
                int32*      pState = context._pIntState;
                const int32 input  = context.isInput( 0 ) ? 1 : 0;
                if ( input == pState[1] )
                    return;
                pState[1] = input;
                if ( pState[2] >= kDelayCapacity )
                {
                    --pState[2];
                    return;
                }
                const int32 slot                = ( pState[3] + pState[2] ) % kDelayCapacity;
                pState[kDelayQueueStart + slot] = static_cast<int32>( context._stepIndex ) + context.toSteps( context.getNumber( 0 ), 1 );
                ++pState[2];
            }

            static bool isDelayStateInRange( const int32* pState ) { return isInRange( pState[2], 0, kDelayCapacity ) && isInRange( pState[3], 0, kDelayCapacity - 1 ); }

            /** @brief Pulse 는 In 이 오르면 seconds 동안 Out 이 참이다. 그 사이에 다시 오르면 처음부터 센다. 상태 int[0] 은 남은 스텝 수이다. */
            static void stepPulse( GimmickNodeContext& context )
            {
                if ( context.isRising( 0 ) )
                    context._pIntState[0] = context.toSteps( context.getNumber( 0 ), 1 );
                context.setOutput( 0, context._pIntState[0] > 0 );
                if ( context._pIntState[0] > 0 )
                    --context._pIntState[0];
            }

            /**
             * @brief Sequence 는 In0..In(count−1) 이 차례로 올라야 Done 이 되고 그 상태가 유지된다. 틀린 입력이 오르면 OnFail 이 나오고 처음부터 다시 한다.
             * @details 한 스텝은 한 걸음만 본다. 기다리던 입력이 오르면 한 칸 나아가고, 다른 입력만 오르면 틀린 것이다. 그래서 같은 버튼을 두 걸음(In0 · In1)에 배선해도 한 번 누름이 두 칸을 가지 않는다.
             *          wrongCountsAsFirst 가 1(기본)이면 틀린 입력이 In0 일 때 첫 걸음으로 센다(번호 자물쇠). 0 이면 틀리면 0 부터다(종 · 피아노 순서 퍼즐).
             *          Reset 이 오르면 처음으로 돌아간다. 상태 int[0] 은 진행 단계이고, int[1] 은 끝났는지 여부이다.
             */
            static void stepSequence( GimmickNodeContext& context )
            {
                int32& progress = context._pIntState[0];
                int32& done     = context._pIntState[1];
                if ( context.isRising( 8 ) )
                {
                    progress = 0;
                    done     = 0;
                }
                const int32 count = MathUtil::clamp( static_cast<int32>( context.getNumber( 0 ) ), 1, 8 );
                bool        bStep = false;
                bool        bFail = false;
                if ( done == 0 && context.isRising( static_cast<uint32>( progress ) ) )
                {
                    ++progress;
                    bStep = true;
                    done  = progress >= count ? 1 : 0;
                }
                else if ( done == 0 )
                {
                    for ( int32 input = 0; input < count; ++input )
                    {
                        bFail = bFail || context.isRising( static_cast<uint32>( input ) );
                    }
                    if ( bFail )
                        progress = context.isRising( 0 ) && context.getNumber( 1 ) != 0.0f ? 1 : 0;
                }
                context.setOutput( 0, done != 0 );
                context.setOutput( 1, bFail );
                context.setOutput( 2, bStep );
            }

            // 진행 단계는 입력 포트 번호(`isRising( progress )`)다. In0..In7 과 Reset(8)까지.
            static bool isSequenceStateInRange( const int32* pState ) { return isInRange( pState[0], 0, 8 ) && isInRange( pState[1], 0, 1 ); }

            // ------------------------------------------------------------------------------
            // 액추에이터: 상태 float[0] 이 오브젝트에 적용하는 값이다(열림, 거리, 높이, 각도)
            // ------------------------------------------------------------------------------
            [[nodiscard]] static bool initializeDoor( GimmickNodeContext& context )
            {
                const bool bOpen        = context.getNumber( 2 ) != 0.0f;
                context._pFloatState[0] = bOpen ? 1.0f : 0.0f;
                context.setOutput( 0, bOpen );
                context.setOutput( 1, bOpen == false );
                return true;
            }

            /** @brief Door 의 입력은 Open(수준), Toggle(오름), Lock(수준, 멈춤)이고, 출력은 Opened, Closed, Moving, OnOpened, OnClosed 이다. */
            static void stepDoor( GimmickNodeContext& context )
            {
                if ( context.isRising( 1 ) )
                    context._pIntState[0] ^= 1;
                const bool    bWantOpen = context.isInputHigh( 0, context.getNumber( 2 ) != 0.0f ) != ( context._pIntState[0] != 0 );
                float32&      openness  = context._pFloatState[0];
                const float32 previous  = openness;
                if ( context.isInput( 2 ) == false )
                {
                    const float32 duration = bWantOpen ? context.getNumber( 0 ) : context.getNumber( 1 );
                    const float32 delta    = duration > 0.0f ? context._stepTime / duration : 1.0f;
                    openness               = MathUtil::clamp( openness + ( bWantOpen ? delta : -delta ), 0.0f, 1.0f );
                }
                const bool bOpened = openness >= 1.0f;
                const bool bClosed = openness <= 0.0f;
                context.setOutput( 3, bOpened && context.wasOutput( 0 ) == false );
                context.setOutput( 4, bClosed && context.wasOutput( 1 ) == false );
                context.setOutput( 0, bOpened );
                context.setOutput( 1, bClosed );
                context.setOutput( 2, openness != previous );
            }

            [[nodiscard]] static bool initializeElevator( GimmickNodeContext& context )
            {
                vector<float32> floors;
                if ( XMLReadUtil::parseFloatList( context.getText( 0 ), kMaxElevatorFloor, floors ) == false )
                    return failParam( context, "floors needs 1..kMaxElevatorFloor numeric heights (\"0 4 8\")" );
                const uint32 floorCount = static_cast<uint32>( floors.size() );
                for ( uint32 floor = 0; floor < floorCount; ++floor )
                {
                    context._pFloatState[1 + floor] = floors[floor];
                }
                context._pIntState[1]   = static_cast<int32>( floorCount );
                context._pIntState[0]   = MathUtil::clamp( static_cast<int32>( context.getNumber( 2 ) ), 0, static_cast<int32>( floorCount ) - 1 );
                context._pFloatState[0] = context._pFloatState[1 + context._pIntState[0]];
                return true;
            }

            /** @brief Elevator 의 입력은 Up, Down, Call0..Call3(오름)이고, 출력은 Moving, OnArrive, AtBottom, AtTop 이다. 상태 float[0] 은 높이, [1..] 은 층별 높이, int[0] 은 목표 층이다. */
            static void stepElevator( GimmickNodeContext& context )
            {
                int32&      target     = context._pIntState[0];
                const int32 floorCount = context._pIntState[1];
                if ( context.isRising( 0 ) )
                    target = MathUtil::min( target + 1, floorCount - 1 );
                if ( context.isRising( 1 ) )
                    target = MathUtil::max( target - 1, 0 );
                for ( int32 call = 0; call < 4 && call < floorCount; ++call )
                {
                    if ( context.isRising( static_cast<uint32>( 2 + call ) ) )
                        target = call;
                }
                float32&      height = context._pFloatState[0];
                const float32 goal   = context._pFloatState[1 + target];
                const float32 delta  = MathUtil::max( 0.0f, context.getNumber( 1 ) ) * context._stepTime;
                const bool    bReach = MathUtil::abs( goal - height ) <= delta;
                height               = bReach ? goal : height + ( goal > height ? delta : -delta );
                const bool bMoving   = bReach == false;
                context.setOutput( 1, bReach && context.wasOutput( 0 ) );
                context.setOutput( 0, bMoving );
                context.setOutput( 2, bReach && target == 0 );
                context.setOutput( 3, bReach && target == floorCount - 1 );
            }

            static bool isElevatorStateInRange( const int32* pState )
            {
                return isInRange( pState[1], 1, kMaxElevatorFloor ) && isInRange( pState[0], 0, pState[1] - 1 );
            }

            // 방향 [1] 은 진행에 더하는 걸음(±1), 모드 [3] · 곡선 [4] 는 열거형으로 바꿔 쓴다.
            static bool isMoverStateInRange( const int32* pState )
            {
                return MathUtil::abs( pState[1] ) == 1 && isEnumerator<LoopMode>( pState[3] ) && isEnumerator<BlendCurve>( pState[4] );
            }

            /**
             * @brief Rotator 의 입력은 Enable(수준, 연결이 없으면 autoStart)과 Reverse(수준)이고, 출력은 Rotating, AtTarget, AtRest 이다. 상태 float[0] 은 각도(도)이다.
             * @details targetAngle 이 0 이면 켜진 동안 계속 돈다. 각도는 0..360 으로 감긴다. 0 이 아니면 켜졌을 때 그 각도로, 꺼졌을 때 0 으로 speed(도/초)로 움직인다. 도개교와 회전문이 이 방식이다.
             */
            static void stepRotator( GimmickNodeContext& context )
            {
                float32&      angle    = context._pFloatState[0];
                const float32 speed    = context.getNumber( 0 );
                const float32 target   = context.getNumber( 1 );
                const bool    bEnabled = context.isInputHigh( 0, context.getNumber( 2 ) != 0.0f );
                const float32 previous = angle;
                if ( target == 0.0f )
                {
                    if ( bEnabled )
                    {
                        angle = MathUtil::fmod( angle + speed * context._stepTime * ( context.isInput( 1 ) ? -1.0f : 1.0f ), kFullTurnDegrees );
                        if ( angle < 0.0f )
                            angle += kFullTurnDegrees;
                    }
                }
                else
                {
                    const float32 goal  = bEnabled ? target : 0.0f;
                    const float32 delta = MathUtil::abs( speed ) * context._stepTime;
                    angle               = MathUtil::abs( goal - angle ) <= delta ? goal : angle + ( goal > angle ? delta : -delta );
                }
                context.setOutput( 0, angle != previous );
                context.setOutput( 1, target != 0.0f && angle == target );
                context.setOutput( 2, angle == 0.0f );
            }

            [[nodiscard]] static bool initializeSpawner( GimmickNodeContext& context )
            {
                const int32 maxCount = static_cast<int32>( context.getNumber( 0 ) );
                const int32 maxAlive = static_cast<int32>( context.getNumber( 3 ) );
                if ( isInRange( maxCount, 1, kMaxSpawnerCount ) == false )
                    return failParam( context, "maxCount must be 1..kMaxSpawnerCount (256)" );
                return isInRange( maxAlive, 1, kMaxSpawnerCount ) || failParam( context, "maxAlive must be 1..kMaxSpawnerCount (256)" );
            }

            /**
             * @brief Spawner 의 입력은 Spawn 과 Reset(오름)이고, 출력은 OnSpawn 과 Exhausted 이다. 매개변수는 maxCount · prefab · offset · maxAlive(둘 다 1..kMaxSpawnerCount)이다. 상태 int[0] 은 Reset 뒤로 스폰한 수이다.
             * @details 낼 수 있는 수를 두 값으로 묶는다(소스 엔진 `npc_maker` 의 MaxNPCCount · MaxLiveChildren, UEFN Creature Spawner 의 총 스폰 한도 · 동시 수와 같은 짝).
             *          maxCount 는 Reset 사이의 누계, maxAlive 는 지금 살아 있는 수의 상한이다. 살아 있는 수는 바깥이 `_triggerValue` 로 넣는다(`GimmickComponent::countLiveSpawns`).
             *          누계만 보면 Reset 을 타이머에 이은 회로가 오브젝트를 끝없이 늘린다. 살아 있는 수가 찬 동안의 Spawn 은 내지 않고 누계에도 세지 않는다.
             */
            static void stepSpawner( GimmickNodeContext& context )
            {
                if ( context.isRising( 1 ) )
                    context._pIntState[0] = 0;
                const int32 maxCount   = static_cast<int32>( context.getNumber( 0 ) );
                const int32 maxAlive   = static_cast<int32>( context.getNumber( 3 ) );
                const bool  bExhausted = context._pIntState[0] >= maxCount;
                const bool  bFull      = MathUtil::roundToInt<int32>( context._triggerValue ) >= maxAlive;
                const bool  bBlocked   = bExhausted || bFull;
                const bool  bSpawn     = context.isRising( 0 ) && bBlocked == false;
                if ( bSpawn )
                    ++context._pIntState[0];
                context.setOutput( 0, bSpawn );
                context.setOutput( 1, context._pIntState[0] >= maxCount );
            }

            [[nodiscard]] static bool initializeHazard( GimmickNodeContext& context )
            {
                const int32 onSteps   = context.toSteps( context.getNumber( 0 ), 1 );
                const int32 offSteps  = context.getNumber( 1 ) > 0.0f ? context.toSteps( context.getNumber( 1 ), 1 ) : 0;
                context._pIntState[0] = context.toSteps( context.getNumber( 2 ), 0 ) % ( onSteps + offSteps );
                return true;
            }

            /**
             * @brief Hazard 의 입력은 Enable(수준, 연결이 없으면 startEnabled)이고, 출력은 Active, OnActivate, OnDamageTick 이다. onTime 동안 켜지고 offTime 동안 꺼지는 것을
             *        반복하며(offTime 이 0 이면 항상 켜짐), phase 로 시작 시점을 민다. 켜진 동안 damageInterval 마다 OnDamageTick 을 낸다. 켜지는 스텝에 한 번 낸다.
             */
            static void stepHazard( GimmickNodeContext& context )
            {
                const int32 onSteps  = context.toSteps( context.getNumber( 0 ), 1 );
                const int32 offSteps = context.getNumber( 1 ) > 0.0f ? context.toSteps( context.getNumber( 1 ), 1 ) : 0;
                const bool  bEnabled = context.isInputHigh( 0, context.getNumber( 3 ) != 0.0f );
                bool        bActive  = false;
                if ( bEnabled )
                {
                    bActive = offSteps == 0 || context._pIntState[0] < onSteps;
                    if ( offSteps > 0 )
                        context._pIntState[0] = ( context._pIntState[0] + 1 ) % ( onSteps + offSteps );
                }
                const bool bActivated = bActive && context.wasOutput( 0 ) == false;
                bool       bTick      = false;
                if ( bActivated )
                {
                    context._pIntState[1] = 0;
                    bTick                 = true;
                }
                else if ( bActive )
                {
                    ++context._pIntState[1];
                    if ( context._pIntState[1] >= context.toSteps( context.getNumber( 5 ), 1 ) )
                    {
                        context._pIntState[1] = 0;
                        bTick                 = true;
                    }
                }
                context.setOutput( 0, bActive );
                context.setOutput( 1, bActivated );
                context.setOutput( 2, bTick );
            }

            /**
             * @brief Light 와 Enable 은 입력 0(수준, 연결이 없으면 매개변수 0)과 Toggle(오름)을 받아 출력 0 하나를 낸다(Lit · Enabled). Enable 은 씬 쪽이 대상 오브젝트를 켜고 끈다.
             * @details 상태 int[0] 은 뒤집힘 여부이다.
             */
            static void stepSwitch( GimmickNodeContext& context )
            {
                if ( context.isRising( 1 ) )
                    context._pIntState[0] ^= 1;
                context.setOutput( 0, context.isInputHigh( 0, context.getNumber( 0 ) != 0.0f ) != ( context._pIntState[0] != 0 ) );
            }

            /** @brief Sound 의 입력은 Play(오름)이고, 출력은 OnPlay 이다. 소리 경로(sound)는 씬 쪽이 정한다. */
            static void stepSound( GimmickNodeContext& context ) { context.setOutput( 0, context.isRising( 0 ) ); }

            [[nodiscard]] static bool initializeEnable( GimmickNodeContext& context )
            {
                context.setOutput( 0, context.getNumber( 0 ) != 0.0f );
                return true;
            }

            /** @brief 무버가 한 스텝 간 결과입니다. */
            struct MoverStep
            {
                bool _bMoving{ false };
                bool _bArrive{ false };
            };

            /** @brief 모드 하나가 진행 스텝 `pState[0]`(방향 `[1]`, 남은 멈춤 `[2]`)을 한 걸음 옮기는 함수입니다. */
            using MoverAdvanceFunction = MoverStep ( * )( int32* pState, int32 totalSteps, bool bReverse, int32 pauseSteps );

            static MoverStep advanceMoverOnce( int32* pState, int32 totalSteps, bool bReverse, int32 /*pauseSteps*/ )
            {
                const int32 target = bReverse ? 0 : totalSteps;
                if ( pState[0] == target )
                    return MoverStep{};
                pState[0] += pState[0] < target ? 1 : -1;
                return MoverStep{ true, pState[0] == target };
            }

            static MoverStep advanceMoverLoop( int32* pState, int32 totalSteps, bool bReverse, int32 pauseSteps )
            {
                const int32 direction = bReverse ? -1 : 1;
                if ( direction > 0 && pState[0] >= totalSteps )
                    pState[0] = 0;
                else if ( direction < 0 && pState[0] <= 0 )
                    pState[0] = totalSteps;
                pState[0] += direction;
                const bool bArrive = direction > 0 ? pState[0] >= totalSteps : pState[0] <= 0;
                if ( bArrive )
                    pState[2] = pauseSteps;
                return MoverStep{ true, bArrive };
            }

            static MoverStep advanceMoverPingPong( int32* pState, int32 totalSteps, bool /*bReverse*/, int32 pauseSteps )
            {
                pState[0] += pState[1];
                const bool bAtEnd   = pState[0] >= totalSteps;
                const bool bAtStart = bAtEnd == false && pState[0] <= 0;
                if ( bAtEnd )
                {
                    pState[0] = totalSteps;
                    pState[1] = kBackwardStep;
                }
                else if ( bAtStart )
                {
                    pState[0] = 0;
                    pState[1] = 1;
                }
                const bool bArrive = bAtEnd || bAtStart;
                if ( bArrive )
                    pState[2] = pauseSteps;
                return MoverStep{ true, bArrive };
            }

            /** @brief 무버가 @p mode 에서 한 걸음 가는 함수입니다. 모드를 더하면 이 표의 한 줄과 그 함수를 더한다. 줄이 없는 모드는 nullptr 이고 `initializeMover` 가 거절합니다. */
            static MoverAdvanceFunction findMoverAdvance( LoopMode mode )
            {
                struct ModeRow
                {
                    LoopMode             _mode;
                    MoverAdvanceFunction _pAdvance;
                };
                static constexpr ModeRow kModes[] = {
                    {    LoopMode::Once,     &advanceMoverOnce},
                    {    LoopMode::Loop,     &advanceMoverLoop},
                    {LoopMode::PingPong, &advanceMoverPingPong},
                };
                for ( const ModeRow& row : kModes )
                {
                    if ( row._mode == mode )
                        return row._pAdvance;
                }
                return nullptr;
            }

            /** @brief Mover 의 초기화(`mode` · `curve` 읽기)입니다. `mode` 는 공용 `LoopMode` 의 열거자 이름(`Once` · `Loop` · `PingPong`)으로 적는다. 모르는 이름이면 이유를 적고 false 입니다. */
            [[nodiscard]] static bool initializeMover( GimmickNodeContext& context )
            {
                const optional<LoopMode> mode = tryParseEnum<LoopMode>( context.getText( 1 ) );
                if ( mode.has_value() == false )
                    return failParam( context, "mode must be Once, Loop or PingPong" );
                if ( findMoverAdvance( *mode ) == nullptr )
                    return failParam( context, "mode has no Mover step function" );
                context._pIntState[3]            = static_cast<int32>( *mode );
                const optional<BlendCurve> curve = tryParseEnum<BlendCurve>( context.getText( 2 ) );
                if ( curve.has_value() == false )
                    return failParam( context, "curve is not a BlendCurve name (Linear, EaseIn, EaseOut, EaseInOut, SmoothStep, Cubic, Exponential)" );
                context._pIntState[4] = static_cast<int32>( *curve );
                context._pIntState[1] = 1;
                context.setOutput( 0, true );
                return true;
            }

            /**
             * @brief Mover 는 경로(호 길이)를 따라 speed(m/s)로 움직입니다. 입력은 Enable(수준, 연결이 없으면 autoStart), Reverse(수준), Restart(오름)이고,
             *        출력은 AtStart, AtEnd, Moving, OnArrive 입니다. 모드는 Once, Loop, PingPong 이고, 곡선은 curve 이며, 끝에서 pause 초 동안 멈춥니다.
             * @details 진행은 정수 스텝 p(0..P, P = ⌈길이 / 속도 / 스텝⌉)로 센다. 그래서 끝에 닿는 스텝이 정확히 정해지고 누적 오차가 없다. 거리는 곡선(p / P) × 길이이다.
             *          상태 float[0] 은 거리, int[0] 은 p, [1] 은 방향, [2] 는 남은 멈춤, [3] 은 모드, [4] 는 곡선이다.
             */
            static void stepMover( GimmickNodeContext& context )
            {
                int32*        pState     = context._pIntState;
                const float32 length     = context._pathLength > 0.0f ? context._pathLength : context.getNumber( 5 );
                const float32 speed      = context.getNumber( 0 );
                const bool    bCanMove   = length > 0.0f && speed > 0.0f && context._stepTime > 0.0f;
                const int32   totalSteps = bCanMove ? MathUtil::max( 1, MathUtil::roundToIntClamped<int32>( MathUtil::ceil( length / speed / context._stepTime - MathUtil::kLooseEpsilon ) ) ) : 1;
                if ( context.isRising( 2 ) )
                {
                    pState[0] = 0;
                    pState[1] = 1;
                    pState[2] = 0;
                }
                const bool     bEnabled = bCanMove && context.isInputHigh( 0, context.getNumber( 4 ) != 0.0f );
                const bool     bReverse = context.isInput( 1 );
                const LoopMode mode     = static_cast<LoopMode>( pState[3] );
                bool           bMoving  = false;
                bool           bArrive  = false;
                if ( bEnabled && pState[2] > 0 )
                {
                    --pState[2];
                }
                else if ( bEnabled )
                {
                    const MoverAdvanceFunction pAdvance = findMoverAdvance( mode );
                    const MoverStep            step     = pAdvance != nullptr ? pAdvance( pState, totalSteps, bReverse, context.toSteps( context.getNumber( 3 ), 0 ) ) : MoverStep{};
                    bMoving                             = step._bMoving;
                    bArrive                             = step._bArrive;
                }
                pState[0] = MathUtil::clamp( pState[0], 0, totalSteps );
                BlendCurveDef curveDef;
                curveDef._curve         = static_cast<BlendCurve>( pState[4] );
                const float32 weight    = curveDef.evaluateWeight( static_cast<float32>( pState[0] ) / static_cast<float32>( totalSteps ) );
                context._pFloatState[0] = bCanMove ? weight * length : 0.0f;
                context.setOutput( 0, pState[0] <= 0 );
                context.setOutput( 1, pState[0] >= totalSteps );
                context.setOutput( 2, bMoving );
                context.setOutput( 3, bArrive );
            }
        };
    } // namespace

    int32 GimmickNodeContext::toSteps( float32 seconds, int32 minSteps ) const
    {
        if ( _stepTime <= 0.0f )
            return minSteps;
        return MathUtil::max( minSteps, MathUtil::roundToIntClamped<int32>( seconds / _stepTime ) ); // 초는 데이터 칸이라 스텝 수가 int32 를 넘을 수 있다
    }

    void GimmickNodeContext::setOutput( uint32 port, bool bValue )
    {
        if ( bValue )
            _outputBits |= 1u << port;
        else
            _outputBits &= ~( 1u << port );
    }

    optional<uint32> GimmickNodeType::findInput( const hashed_string& name ) const
    {
        return VectorUtil::findIndex<uint32>( _inputs, name );
    }

    optional<uint32> GimmickNodeType::findOutput( const hashed_string& name ) const
    {
        return VectorUtil::findIndex<uint32>( _outputs, name );
    }

    optional<uint32> GimmickNodeType::findParam( const hashed_string& name ) const
    {
        return VectorUtil::findIndexBy<&GimmickParamInfo::_name, uint32>( _paramList, name );
    }

    SubsystemInitResult GimmickNodeRegistrySubsystem::initializeSubsystem()
    {
        // 종류 이름이 hashed_string 이라 이름 풀(코어 범위)이 선 뒤에 채운다 — 서브시스템 기동이 그 순서를 지킨다. 다시 세우면 처음부터 채운다.
        _registry.clear();
        GimmickNodeRegistry::registerBuiltinTypes( _registry );
        return SubsystemInitResult::Succeeded;
    }

    void GimmickNodeRegistrySubsystem::shutdownSubsystem()
    {
        _registry.clear();
    }

    GimmickNodeRegistry::GimmickNodeRegistry()
        : _registry{ "GimmickNodeRegistry", RegistrationOrder::Insertion, TextCase::IgnoreCase }
        , _typeHashIndex{}
    {
    }

    void GimmickNodeRegistry::clear()
    {
        _registry.clear();
        _typeHashIndex = NameHashIndex<uint32>{};
    }

    bool GimmickNodeRegistry::registerType( const GimmickNodeType& type )
    {
        const bool bTooManyPorts = type._inputs.size() > GimmickNodeRegistryInternal::kMaxPortCount ||
                                   type._outputs.size() > GimmickNodeRegistryInternal::kMaxPortCount;
        // 상태 슬롯 상한은 회로 상태의 스키마 결합형 상한이다. 여기서 막아 두면 만들어진 회로의 상태는 늘 쓸 수 있다.
        const bool bTooManySlots = type._floatStateCount > GimmickNodeState::kMaxSlotCount || type._intStateCount > GimmickNodeState::kMaxSlotCount;
        // 대상 종류 없는 에셋 매개변수는 아무 경로나 받고, 다른 형식에 단 종류는 아무도 보지 않는다.
        const bool bBadAssetParam = VectorUtil::findIndexIf( type._paramList, []( const GimmickParamInfo& paramInfo )
        { return ( paramInfo._type == GimmickParamType::Asset ) != ( paramInfo._pAssetType != nullptr ); } )
                                        .has_value();
        const bool bInvalidType   = bTooManyPorts || bTooManySlots || bBadAssetParam || type._pStep == nullptr;
        if ( bInvalidType )
            return false;
        const expected<void> assigned = _typeHashIndex.assign( type._name.view(), type._name.getHash() );
        if ( assigned.has_value() == false )
        {
            SW_LOG_ERROR_ID( "Gimmick.NodeTypeHashClash", "Logic circuit node type names '%#' share a 32-bit name hash - circuit states record the type by that hash; rename one", assigned.error().detail() );
            return false;
        }
        return _registry.addOwnedLogged( make_unique<GimmickNodeType>( type ), "Logic circuit node type", type._name.view() ) == RegistrationResult::Added;
    }

    const GimmickNodeType* GimmickNodeRegistry::findType( const hashed_string& name ) const
    {
        return _registry.findByName( name.view() );
    }

    void GimmickNodeRegistry::registerBuiltinTypes( GimmickNodeRegistry& inoutRegistry )
    {
        using Internal                   = GimmickNodeRegistryInternal;
        constexpr GimmickNodeCategory kS = GimmickNodeCategory::Trigger;
        constexpr GimmickNodeCategory kO = GimmickNodeCategory::Operator;
        constexpr GimmickNodeCategory kA = GimmickNodeCategory::Actuator;
        constexpr GimmickParamType    kV = GimmickParamType::Vector;
        constexpr GimmickParamType    kT = GimmickParamType::Text;
        using Scene                      = GimmickSceneOps;
        constexpr auto kNeedNothing      = GimmickSceneBinding::TargetNeed::Nothing;
        constexpr auto kNeedTrigger      = GimmickSceneBinding::TargetNeed::Trigger;
        constexpr auto kNeedSensor       = GimmickSceneBinding::TargetNeed::OverlapSensor;
        // 씬에서 일이 있는 종류는 `withScene` 으로 단다. 칸 순서: { 매개변수 이름, 출력 이름, 펄스, 대상에 있어야 하는 것, 묶기, 틱 밖 받기, 읽기, 적용, 월드 플래그 매개변수 }
        const GimmickNodeType types[] = {
            // 트리거
            Internal::withScene( Internal::makeType( "Volume", kS, {},
                                                     { "Occupied", "Empty", "OnEnter", "OnExit" },
                                                     { Internal::makeParam( "minCount", "1" ) },
                                                     0, 1, nullptr,
                                                     &Internal::stepVolume ),
                                 { {}, nullptr, false, kNeedSensor, nullptr, nullptr, &Scene::readVolume, nullptr }
                ),
            Internal::withScene( Internal::makeType( "PressurePlate", kS, {},
                                                     { "Pressed", "OnPress", "OnRelease" },
                                                     { Internal::makeParam( "threshold", "1" ), Internal::makeParam( "latch", "0" ) },
                                                     0, 1, nullptr, &Internal::stepPressurePlate ),
                                 { {}, nullptr, false, kNeedSensor, nullptr, &Scene::samplePlateWeight, &Scene::readPressurePlate, nullptr }
                ),
            Internal::withScene( Internal::makeType( "Laser", kS, {},
                                                     { "Blocked", "Clear", "OnBlock", "OnClear" },
                                                     { Internal::makeParam( "range", "10" ), Internal::makeParam( "direction", "0 0 1", kV ) },
                                                     0, 1, nullptr, &Internal::stepBinaryTrigger ),
                                 { { "direction", "range" }, nullptr, false, kNeedNothing, nullptr, nullptr, &Scene::readLaser, nullptr }
                ),
            Internal::withScene( Internal::makeType( "Signal", kS, {},
                                                     { "Active", "Inactive", "OnActivate", "OnDeactivate" },
                                                     {},
                                                     0, 1, nullptr, &Internal::stepBinaryTrigger ),
                                 { {}, nullptr, false, kNeedTrigger, nullptr, nullptr, &Scene::readSignal, nullptr }
                ),
            Internal::withScene( Internal::makeType( "Proximity", kS, {},
                                                     { "Near", "Far", "OnApproach", "OnLeave" },
                                                     { Internal::makeParam( "radius", "3" ), Internal::makeParam( "tag", "", kT ), Internal::makeParam( "planar", "0" ) },
                                                     0, 1, nullptr,
                                                     &Internal::stepProximity ),
                                 { { "tag", "planar" }, nullptr, false, kNeedNothing, &Scene::bindProximity, nullptr, &Scene::readProximity, nullptr }
                ),
            Internal::makeType( "Timer", kS, { "Enable", "Reset" },
                                { "OnTick", "Running" },
                                { Internal::makeParam( "interval", "1" ), Internal::makeParam( "startEnabled", "1" ), Internal::makeParam( "repeat", "1" ) },
                                0, 2, nullptr,
                                &Internal::stepTimer ),
            Internal::withScene( Internal::makeType( "Damage", kS, { "Reset" },
                                                     { "OnDamaged", "Broken" },
                                                     { Internal::makeParam( "threshold", "0" ), Internal::makeParam( "health", "0" ) },
                                                     1, 2, nullptr,
                                                     &Internal::stepDamage, nullptr, &Internal::isEventStateInRange ),
                                 { {}, nullptr, false, kNeedTrigger, nullptr, nullptr, &Scene::readDamage, nullptr }
                ),
            Internal::withScene( Internal::makeType( "Interaction", kS, {},
                                                     { "OnUsed", "Toggled" },
                                                     {},
                                                     0, 2, nullptr, &Internal::stepInteraction, nullptr, &Internal::isEventStateInRange ),
                                 { {}, nullptr, false, kNeedTrigger, nullptr, nullptr, &Scene::readInteraction, nullptr }
                ),
            Internal::makeType( "Constant", kS, {},
                                { "Out" },
                                { Internal::makeParam( "value", "1" ) },
                                0, 0, nullptr, &Internal::stepConstant ),
            // 연산자
            Internal::makeType( "And", kO, { "A", "B", "C", "D" },
                                { "Out" },
                                {},
                                0, 0, nullptr, &Internal::stepAnd ),
            Internal::makeType( "Or", kO, { "A", "B", "C", "D" },
                                { "Out" },
                                {},
                                0, 0, nullptr, &Internal::stepOr ),
            Internal::makeType( "Xor", kO, { "A", "B", "C", "D" },
                                { "Out" },
                                {},
                                0, 0, nullptr, &Internal::stepXor ),
            Internal::makeType( "Not", kO, { "In" },
                                { "Out" },
                                {},
                                0, 0, nullptr, &Internal::stepNot ),
            Internal::makeType( "Toggle", kO, { "In", "Reset" },
                                { "Out" },
                                { Internal::makeParam( "start", "0" ) },
                                0, 1, &Internal::initializeStartBit, &Internal::stepToggle ),
            Internal::makeType( "Latch", kO, { "Set", "Reset" },
                                { "Out" },
                                { Internal::makeParam( "start", "0" ) },
                                0, 1, &Internal::initializeStartBit, &Internal::stepLatch ),
            Internal::makeType( "Counter", kO, { "Count", "Down", "Reset" },
                                { "Reached", "OnReached", "OnFail" },
                                { Internal::makeParam( "target", "1" ), Internal::makeParam( "window", "0" ) },
                                0, 2, nullptr, &Internal::stepCounter ),
            Internal::makeType( "Delay", kO, { "In" },
                                { "Out" },
                                { Internal::makeParam( "seconds", "1" ) },
                                0,
                                static_cast<uint16>( Internal::kDelayQueueStart + Internal::kDelayCapacity ), nullptr, &Internal::stepDelay, &Internal::commitDelay,
                                &Internal::isDelayStateInRange ),
            Internal::makeType( "Pulse", kO, { "In" },
                                { "Out" },
                                { Internal::makeParam( "seconds", "1" ) },
                                0, 1, nullptr, &Internal::stepPulse ),
            Internal::makeType( "Sequence", kO, { "In0", "In1", "In2", "In3", "In4", "In5", "In6", "In7", "Reset" },
                                { "Done", "OnFail", "OnStep" },
                                { Internal::makeParam( "count", "2" ), Internal::makeParam( "wrongCountsAsFirst", "1" ) },
                                0, 2, nullptr, &Internal::stepSequence, nullptr,
                                &Internal::isSequenceStateInRange ),
            // 액추에이터
            Internal::withScene( Internal::makeType( "Door", kA, { "Open", "Toggle", "Lock" },
                                                     { "Opened", "Closed", "Moving", "OnOpened", "OnClosed" },
                                                     { Internal::makeParam( "openTime", "1" ), Internal::makeParam( "closeTime", "1" ), Internal::makeParam( "startOpen", "0" ),
                                                                    Internal::makeParam( "openOffset", "0 0 0", kV ), Internal::makeParam( "openRotation", "0 0 0", kV ) },
                                                     1, 1, &Internal::initializeDoor, &Internal::stepDoor ),
                                 { { "openOffset", "openRotation" }, nullptr, false, kNeedNothing, nullptr, nullptr, nullptr, &Scene::applyDoor }
                ),
            Internal::withScene( Internal::makeType( "Mover", kA, { "Enable", "Reverse", "Restart" },
                                                     { "AtStart", "AtEnd", "Moving", "OnArrive" },
                                                     { Internal::makeParam( "speed", "1" ), Internal::makeParam( "mode", "Once", kT ), Internal::makeParam( "curve", "Linear", kT ),
                                                                    Internal::makeParam( "pause", "0" ), Internal::makeParam( "autoStart", "1" ), Internal::makeParam( "length", "0" ),
                                                                    Internal::makeParam( "faceForward", "0" ) },
                                                     1, 5, &Internal::initializeMover, &Internal::stepMover, nullptr, &Internal::isMoverStateInRange ),
                                 { { "faceForward" }, nullptr, false, kNeedNothing, &Scene::bindMover, nullptr, nullptr, &Scene::applyMover }
                ),
            Internal::withScene( Internal::makeType( "Elevator", kA, { "Up", "Down", "Call0", "Call1", "Call2", "Call3" },
                                                     { "Moving", "OnArrive", "AtBottom", "AtTop" },
                                                     { Internal::makeParam( "floors", "0 4", kT ), Internal::makeParam( "speed", "2" ), Internal::makeParam( "startFloor", "0" ),
                                                                    Internal::makeParam( "axis", "0 1 0", kV ) },
                                                     static_cast<uint16>( 1 + Internal::kMaxElevatorFloor ), 2, &Internal::initializeElevator, &Internal::stepElevator, nullptr,
                                                     &Internal::isElevatorStateInRange ),
                                 { { "axis" }, nullptr, false, kNeedNothing, nullptr, nullptr, nullptr, &Scene::applyElevator }
                ),
            Internal::withScene( Internal::makeType( "Rotator", kA, { "Enable", "Reverse" },
                                                     { "Rotating", "AtTarget", "AtRest" },
                                                     { Internal::makeParam( "speed", "90" ), Internal::makeParam( "targetAngle", "0" ), Internal::makeParam( "autoStart", "1" ),
                                                                    Internal::makeParam( "axis", "0 1 0", kV ) },
                                                     1, 0, nullptr, &Internal::stepRotator ),
                                 { { "axis" }, nullptr, false, kNeedNothing, nullptr, nullptr, nullptr, &Scene::applyRotator }
                ),
            Internal::withScene( Internal::makeType( "Spawner", kA, { "Spawn", "Reset" },
                                                     { "OnSpawn", "Exhausted" },
                                                     { Internal::makeParam( "maxCount", "1" ), Internal::makeAssetParam( "prefab", PrefabAssetType::kAssetType ), Internal::makeParam( "offset", "0 0 0", kV ),
                                                                    Internal::makeParam( "maxAlive", "256" ) }, // 적지 않으면 천장(`kMaxSpawnerCount`)이다 — 있던 회로의 누계 동작은 그대로다
                                                     0, 1, &Internal::initializeSpawner, &Internal::stepSpawner ),
                                 { { "prefab", "offset" }, "OnSpawn", true, kNeedNothing, nullptr, nullptr, &Scene::readSpawner, &Scene::applySpawner }
                ),
            Internal::withScene( Internal::makeType( "Hazard", kA, { "Enable" },
                                                     { "Active", "OnActivate", "OnDamageTick" },
                                                     { Internal::makeParam( "onTime", "1" ), Internal::makeParam( "offTime", "0" ), Internal::makeParam( "phase", "0" ),
                                                                    Internal::makeParam( "startEnabled", "1" ), Internal::makeParam( "damage", "10" ), Internal::makeParam( "damageInterval", "0.5" ) },
                                                     0, 2, &Internal::initializeHazard, &Internal::stepHazard ),
                                 { { "damage" }, "OnDamageTick", true, kNeedSensor, nullptr, nullptr, nullptr, &Scene::applyHazard }
                ),
            Internal::withScene( Internal::makeType( "Light", kA, { "On", "Toggle" },
                                                     { "Lit" },
                                                     { Internal::makeParam( "startOn", "0" ), Internal::makeParam( "intensity", "1" ) },
                                                     0, 1, nullptr,
                                                     &Internal::stepSwitch ),
                                 { { "intensity" }, "Lit", false, kNeedNothing, nullptr, nullptr, nullptr, &Scene::applyLight }
                ),
            Internal::withScene( Internal::makeType( "Sound", kA, { "Play" },
                                                     { "OnPlay" },
                                                     { Internal::makeAssetParam( "sound", AudioPlayableAsset::kAssetType ) },
                                                     0, 0, nullptr, &Internal::stepSound ),
                                 { { "sound" }, "OnPlay", true, kNeedNothing, nullptr, nullptr, nullptr, &Scene::applySound }
                ),
            Internal::withScene( Internal::makeType( "Enable", kA, { "Enable", "Toggle" },
                                                     { "Enabled" },
                                                     { Internal::makeParam( "startEnabled", "1" ) },
                                                     0, 1, &Internal::initializeEnable,
                                                     &Internal::stepSwitch ),
                                 { {}, "Enabled", false, kNeedNothing, nullptr, nullptr, nullptr, &Scene::applyEnable }
                ),
            Internal::withScene( Internal::makeType( "Flag", kA, { "In" },
                                                     { "On" },
                                                     { Internal::makeParam( "flag", "", GimmickParamType::Flag ) },
                                                     0, 0, &Internal::initializeFlag, &Internal::stepFlag ),
                                 { {}, nullptr, false, kNeedNothing, nullptr, nullptr, nullptr, nullptr, "flag" }
                ),
        };
        for ( const GimmickNodeType& type : types )
        {
            [[maybe_unused]] const bool bAdded = inoutRegistry.registerType( type );
            SW_ASSERT( bAdded );
        }
    }

    // 엔진 범위 아래 GameFramework 의 자식 범위에 선다 — 기믹 컴포넌트 · 그래프 편집기가 제 타입으로 찾는다.
    SW_MODULE_SUBSYSTEM( Engine, GimmickNodeRegistrySubsystem, GimmickNodeRegistrySubsystem );
} // namespace sw
