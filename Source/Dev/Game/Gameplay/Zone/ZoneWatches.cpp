/**
 * @file ZoneWatches.cpp
 * @brief 지역 효과의 감시 값과 진단 HUD 섹션 `zone` 입니다 — 대상이 든 지역(출처) · 위치 값 · 볼륨 모듈 · 이동 방식 · 물리 필드. 둘이 "대상이 든 지역" 찾기(`forEachZone`) 하나를 함께 쓴다. 반응 컴포넌트의 값(탈출 수 `Zone.EscapeCount` ·
 *        화면 가중치 `Zone.ScreenWeight` · 내린 깊이 `Zone.SinkVisual`)은 그 컴포넌트의 `PROPERTY( Watch )` 다.
 * @details 값 시나리오(늪 · 모래 · 용암 · 바다 · 유황 · 버프 샘 · 스킬 영역 · 즉사 · 무중력 · 빙판 · 가시덩굴)가 이 값으로 판정한다(골든 없음). 읽기만 하고 상태를 바꾸지 않는다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Automation/Interface/AutomationComponentWatch.h"
#include "Dev/Tools/Automation/Interface/AutomationWatchRegistry.h"
#include "Dev/Tools/Console/Interface/DebugHUDRegistrySubsystem.h"
#include "Dev/Tools/Console/Interface/DebugHUDSectionWriter.inl"
#include "Dev/Tools/Console/Interface/GameplayDebugTarget.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Physics/Component/CharacterController2DComponent.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Gameplay/Zone/ZoneContactComponent.h"
#include "Game/Framework/Runtime/Gameplay/Zone/ZoneVolumeComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeInfo.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kZoneWatchesField{};
        template <>
        constexpr PrivateField<&ZoneVolumeComponent::_tracker> kZoneWatchesField<struct Tracker>{};
        template <>
        constexpr PrivateField<&ZoneVolumeComponent::_compiled> kZoneWatchesField<struct Compiled>{};
        template <>
        constexpr PrivateField<&ZoneContactComponent::_listSurfaceZone> kZoneWatchesField<struct ListSurfaceZone>{};

        struct ZoneWatchesInternal
        {
            static constexpr int32 kZoneSectionOrder = 285; ///< 디버그 HUD 섹션 `zone` 의 정렬 순서다

            /** @brief 대상 @p target 이 든 지역마다 @p visit( 출처, 위치 값 ) 을 부릅니다 — 볼륨과 대상의 표면 지역. */
            template <typename TVisit>
            static void forEachZone( const GameObjectManager& manager, const GameObject& target, TVisit&& visit )
            {
                const GameObjectHandle handle = target.getHandle();
                for ( const ZoneVolumeComponent* pVolume : manager.getComponentRegistry().getAll<ZoneVolumeComponent>() )
                {
                    const ZoneTracker::OccupantRecord* pOccupancy = kZoneWatchesField<Tracker>.read( *pVolume ).findOccupancy( handle );
                    if ( pOccupancy != nullptr && pOccupancy->_bEntered == SW_TRUE )
                        visit( pVolume->getSourceName(), pOccupancy->_sample );
                }
                const ZoneContactComponent* pContact = target.getComponent<ZoneContactComponent>();
                if ( pContact == nullptr )
                    return;
                for ( const unique_ptr<ZoneContactComponent::SurfaceZone>& pZone : kZoneWatchesField<ListSurfaceZone>.read( *pContact ) )
                {
                    const ZoneTracker::OccupantRecord* pOccupancy = pZone->_tracker.findOccupancy( handle );
                    if ( pOccupancy != nullptr && pOccupancy->_bEntered == SW_TRUE )
                        visit( pZone->_sourceName, pOccupancy->_sample );
                }
            }

            /** @brief 위치 값 이름의 값입니다. 모르는 이름이면 false 입니다. */
            static bool tryGetSampleValue( const ZoneSample& sample, string_view name, float32& outValue )
            {
                if ( name == "zoneDepth01" )
                    outValue = sample._zoneDepth01;
                else if ( name == "distanceToCenter" )
                    outValue = sample._distanceToCenter;
                else if ( name == "immersion" )
                    outValue = sample._immersion;
                else if ( name == "timeInside" )
                    outValue = sample._timeInside;
                else if ( name == "impactSpeed" )
                    outValue = sample._impactSpeed;
                else
                    return false;
                return true;
            }

            /** @brief 감시 값 `Zone.Value` 입니다. 대상이 든 지역들의 위치 값 중 가장 큰 것이고, 어느 지역에도 없으면 0 입니다. */
            [[nodiscard]] static bool tryGetValue( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const GameObject* pTarget = query.findTargetObject( outValue );
                if ( pTarget == nullptr ) // 대상을 찾았으면 씬이 있다(`AutomationWatchQuery::make`)
                    return false;
                float32 probe = 0.0f;
                if ( tryGetSampleValue( ZoneSample{}, query._key, probe ) == false )
                {
                    outValue.setText( "key must be zoneDepth01, distanceToCenter, immersion, timeInside or impactSpeed" );
                    return false;
                }
                float32 best = 0.0f;
                forEachZone( *query._pManager, *pTarget, [&]( const hashed_string& /*source*/, const ZoneSample& sample )
                {
                    float32 value = 0.0f;
                    (void)tryGetSampleValue( sample, query._key, value ); // 이름은 위에서 봤다
                    best = MathUtil::max( best, value );
                } );
                outValue.setNumber( best );
                return true;
            }

            /** @brief 감시 값 `Zone.Sources` 입니다. 대상이 든 지역의 출처를 이름 순으로 `,` 로 이은 글이고, 없으면 `None` 입니다. */
            [[nodiscard]] static bool tryGetSources( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const GameObject* pTarget = query.findTargetObject( outValue );
                if ( pTarget == nullptr )
                    return false;
                vector<string> listName;
                forEachZone( *query._pManager, *pTarget, [&listName]( const hashed_string& source, const ZoneSample& /*sample*/ )
                { listName.push_back( source.c_str() ); } );
                VectorUtil::sort( listName );
                const string joined = StringUtil::join( listName, "," );
                outValue.setText( joined.empty() ? string_view( "None" ) : string_view( joined ) );
                return true;
            }

            /** @brief 대상 볼륨입니다. 없거나 프로필이 돌지 않으면 까닭을 적고 nullptr 입니다. */
            static const ZoneVolumeComponent* findVolume( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const GameObject*          pTarget = query.findTargetObject();
                const ZoneVolumeComponent* pVolume = pTarget != nullptr ? pTarget->getComponent<ZoneVolumeComponent>() : nullptr;
                // 준비 표시는 런타임만 읽어 getter 가 없다. 개발 구성 반사 칸으로 읽는다.
                const bool bReady = pVolume != nullptr && ZoneVolumeComponent::StaticType()->requireCodeProperty( hashed_string( "_bReady" ) ).getValue<bool>( pVolume );
                if ( bReady == false )
                {
                    outValue.setText( pVolume == nullptr ? query.describeMissing( "ZoneVolumeComponent" ) : string( "the zone volume's profile did not load" ) );
                    return nullptr;
                }
                return pVolume;
            }

            /** @brief 감시 값 `Zone.Modules` 입니다. 대상 볼륨이 도는 모듈 이름(프리셋 · 변형 · 배치 덮어쓰기를 합친 결과)을 차례대로 `,` 로 이은 글입니다. */
            [[nodiscard]] static bool tryGetModules( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const ZoneVolumeComponent* pVolume = findVolume( query, outValue );
                if ( pVolume == nullptr )
                    return false;
                string joined;
                StringUtil::appendJoined( joined, kZoneWatchesField<Compiled>.read( *pVolume ).getModules(), ",", []( const ZoneCompiledBehavior& module )
                { return module._name.c_str(); } );
                outValue.setText( joined );
                return true;
            }

            /** @brief 감시 값 `Zone.Param` 입니다. 대상 볼륨이 도는 모듈 매개변수(key `<모듈>.<매개변수>`)의 글(합친 결과 — 배치가 바꾼 값이 보인다)입니다. */
            [[nodiscard]] static bool tryGetParam( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const ZoneVolumeComponent* pVolume = findVolume( query, outValue );
                string_view                moduleText;
                string_view                paramText;
                if ( pVolume == nullptr )
                    return false;
                if ( StringUtil::trySplitOnce( query._key, '.', moduleText, paramText ) == false )
                {
                    outValue.setText( "key must be <module>.<parameter>" );
                    return false;
                }
                const hashed_string moduleName{ moduleText };
                const hashed_string paramName{ paramText };
                for ( const ZoneCompiledBehavior& module : kZoneWatchesField<Compiled>.read( *pVolume ).getModules() )
                {
                    const ZoneCompiledBehavior::Param* pParam = module._name == moduleName ? module.findParam( paramName ) : nullptr;
                    if ( pParam != nullptr )
                    {
                        outValue.setText( pParam->_text );
                        return true;
                    }
                }
                outValue.setText( "no such module parameter in the zone" );
                return false;
            }

            /** @brief 감시 값 `Character.MovementMode` 입니다. 대상 캐릭터(3D · 2D)의 이동 방식(`Walking` · `Falling` · `Swimming` · `Floating` · `Climbing`)입니다. */
            [[nodiscard]] static bool tryGetMovementMode( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const GameObject*                     pTarget       = query.findTargetObject();
                const CharacterController2DComponent* pController2D = pTarget != nullptr ? pTarget->getComponent<CharacterController2DComponent>() : nullptr;
                if ( pController2D != nullptr )
                {
                    outValue.setEnum( pController2D->getMovementMode() );
                    return true;
                }
                const CharacterControllerComponent* pController = query.findTargetComponent<CharacterControllerComponent>( outValue );
                if ( pController == nullptr )
                    return false;
                outValue.setEnum( pController->getMovementMode() );
                return true;
            }

            /** @brief 감시 값 `Physics.Field` 입니다. 대상(캐릭터 · 강체)이 지난 물리 프레임에 받은 필드 칸(key: gravityScale · drag · fluidDensity · friction · immersion · flowSpeed)입니다. */
            [[nodiscard]] static bool tryGetField( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const GameObject*                   pTarget     = query.findTargetObject();
                const CharacterControllerComponent* pController = pTarget != nullptr ? pTarget->getComponent<CharacterControllerComponent>() : nullptr;
                const RigidBodyComponent*           pBody       = pTarget != nullptr ? pTarget->getComponent<RigidBodyComponent>() : nullptr;
                if ( pController == nullptr && pBody == nullptr )
                {
                    outValue.setText( query.describeMissing( "CharacterControllerComponent or RigidBodyComponent" ) );
                    return false;
                }
                const PhysicsFieldSample& field = pController != nullptr ? pController->getPhysicsField() : pBody->getPhysicsField();
                if ( query._key == "gravityScale" )
                {
                    outValue.setNumber( field._gravityScale );
                }
                else if ( query._key == "drag" )
                {
                    outValue.setNumber( field._drag );
                }
                else if ( query._key == "fluidDensity" )
                {
                    outValue.setNumber( field._fluidDensity );
                }
                else if ( query._key == "friction" )
                {
                    outValue.setNumber( field._friction );
                }
                else if ( query._key == "immersion" )
                {
                    outValue.setNumber( field._immersion );
                }
                else if ( query._key == "flowSpeed" )
                {
                    outValue.setNumber( field._flowVelocity.getLength() );
                }
                else
                {
                    outValue.setText( "key must be gravityScale, drag, fluidDensity, friction, immersion or flowSpeed" );
                    return false;
                }
                return true;
            }

            /** @brief HUD 섹션 `zone` — 디버그 대상이 든 지역의 출처 · 위치 값과 최근 진입 · 이탈입니다. */
            static void writeZone( DebugHUDSectionWriter& writer )
            {
                const GameObjectManager* const pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                // 대상은 지역을 받는 개체다 — 캐릭터(컨트롤러)가 먼저, 없으면 표면 입구를 가진 물체.
                const CharacterControllerComponent* pController = pManager != nullptr ? GameplayDebugTarget::findTargetOrLowestIDComponent<CharacterControllerComponent>( writer.getSceneIterationKey(), *pManager ) : nullptr;
                const ZoneContactComponent*         pContact    = pManager != nullptr && pController == nullptr ? GameplayDebugTarget::findTargetOrLowestIDComponent<ZoneContactComponent>( writer.getSceneIterationKey(), *pManager ) : nullptr;
                const GameObject* const             pTarget     = pController != nullptr ? &pController->getOwner() : ( pContact != nullptr ? &pContact->getOwner() : nullptr );
                if ( pTarget == nullptr )
                {
                    writer.addLine( "target", "none (debug.target <object>)" );
                    return;
                }
                uint32 zoneCount = 0;
                forEachZone( *pManager, *pTarget, [&]( const hashed_string& source, const ZoneSample& sample )
                {
                    writer.addLineFormat( source.c_str(), "depth %# dist %# immersion %# time %# impact %#", sample._zoneDepth01, sample._distanceToCenter, sample._immersion,
                                          sample._timeInside, sample._impactSpeed );
                    ++zoneCount;
                } );
                if ( zoneCount == 0 )
                    writer.addLine( pTarget->getName().c_str(), "in no zone" );
                if ( pController != nullptr )
                {
                    const PhysicsFieldSample& field = pController->getPhysicsField();
                    writer.addLineFormat( "movement", "%# gravity %# drag %# fluid %# friction %#", EnumNameCache::getEnumName( pController->getMovementMode() ), field._gravityScale, field._drag,
                                          field._fluidDensity, field._friction );
                }
            }
        };
    } // namespace

    SW_DEBUG_HUD_SECTION( zone, "zone", "Zones the debug target is in, zone values and movement field", ZoneWatchesInternal::kZoneSectionOrder, DebugHUDSectionFlag::None, &ZoneWatchesInternal::writeZone );

    SW_AUTOMATION_QUERY_WATCH( zoneValue, "Zone.Value", "Largest zone value (key: zoneDepth01, distanceToCenter, immersion, timeInside, impactSpeed) over the zones the target is in; 0 outside every zone",
                               &ZoneWatchesInternal::tryGetValue, true, true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( zoneSources, "Zone.Sources", "Zones the target is in (volume:<name>, surface:<type>) sorted and joined by ','; None outside every zone", &ZoneWatchesInternal::tryGetSources,
                               true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( zoneModules, "Zone.Modules", "Modules the target zone volume runs (preset, variant and placement overrides merged) joined by ','", &ZoneWatchesInternal::tryGetModules,
                               true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( zoneParam, "Zone.Param", "Text of a module parameter the target zone volume runs (key = <module>.<parameter>)", &ZoneWatchesInternal::tryGetParam, true, true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( characterMovementMode, "Character.MovementMode", "Movement mode the target's character controller picked from its physics field (Walking, Falling, Swimming, Floating)",
                               &ZoneWatchesInternal::tryGetMovementMode, true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( physicsField, "Physics.Field", "Physics field the target received last physics frame (key: gravityScale, drag, fluidDensity, friction, immersion, flowSpeed)",
                               &ZoneWatchesInternal::tryGetField, true, true, Simulation );
} // namespace sw
