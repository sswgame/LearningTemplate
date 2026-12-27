#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterWetnessComponent.h"

#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/World/Character/Fit/CharacterSurfaceState.h"
#include "Engine/World/Environment/Water/WaterBodyComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterWetnessSystem.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/World/Environment/WeatherShelter.h"

namespace sw
{
    namespace
    {
        struct CharacterWetnessComponentInternal
        {
            static constexpr Duration kShelterRecastInterval    = Duration::fromMilliseconds( 250 ); ///< 지붕 판정을 다시 쏘는 가장 긴 간격
            static constexpr float32  kShelterRecastMoveSquared = 0.0625f;                           ///< 발이 이 거리(0.25 m)의 제곱만큼 움직이면 다시 쏜다
        };
    } // namespace

    CharacterWetnessComponent::CharacterWetnessComponent( GameObject& owner )
        : Component{ owner }
        , _pendingSeconds{ 0.0f }
        , _waterDepth{ 0.0f }
        , _bShelterKnown{ SW_FALSE }
        , _bSheltered{ SW_FALSE }
        , _bHasLastFeet{ SW_FALSE }
    {
    }

    void CharacterWetnessComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        (void)CharacterWetnessSystem::getOrCreate( manager );
    }

    void CharacterWetnessComponent::onUnregister( GameObjectManager& manager )
    {
        CharacterWetnessSystem::releaseIfUnused( manager );
        Component::onUnregister( manager );
    }

    void CharacterWetnessComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        // 물리 질의와 외형의 표면 쓰기는 틱(워커) 밖에서 한다 — 쌓은 시간을 시스템이 틱 뒤 게임 스레드에서 한 번에 쓴다.
        // 틱이 도는 동안만(플레이) 시간이 쌓이므로 편집 모드에서는 시스템이 돌아도 아무것도 바꾸지 않는다.
        if ( context.getDeltaTime().count() > 0.0f )
            _pendingSeconds += context.getDeltaTime().count();
    }

    void CharacterWetnessComponent::applyExposure( GameObjectManager& manager )
    {
        const float32 seconds = _pendingSeconds;
        _pendingSeconds       = 0.0f;
        if ( seconds <= 0.0f )
            return;
        GameObject&                   owner       = getOwner();
        CharacterAppearanceComponent* pAppearance = getOwner().getComponent<CharacterAppearanceComponent>();
        const SceneComponent*         pScene      = findOwnerScene();
        if ( pAppearance == nullptr || pScene == nullptr )
        {
            SW_LOG_ERROR_ONCE_ID( "CharacterWetness.NoAppearance", "'%#' has a CharacterWetnessComponent without a CharacterAppearanceComponent and a scene component - rain and water change nothing",
                                  getOwnerName().c_str() );
            return;
        }
        if ( pAppearance->hasSurfaceState() == false )
            return; // 외형이 아직 조립 전이거나 표면 채널을 끈 캐릭터다(외형이 까닭을 남긴다)
        CharacterSurfaceState& state = pAppearance->getSurfaceState();
        const float3           feet  = pScene->getWorldPosition();

        // 물: 발 자리의 깊이를 키로 나눈 비율이 잠긴 정도다.
        float32 depth = 0.0f;
        _waterDepth   = WaterBodyComponent::findUnderwaterAt( manager, feet, depth ) != nullptr ? depth : 0.0f;
        _submersion   = MathUtil::saturate( _waterDepth / _bodyHeight );

        // 비: 날씨 값 × 하늘이 열렸는지. 날씨가 없는 씬은 비가 없다(판 상태가 날씨를 열지 않았다).
        const float32 precipitation = MathUtil::max( 0.0f, GameStateComponent::readWeather( manager, _precipitationValue ) );
        const float32 snowfall      = MathUtil::max( 0.0f, GameStateComponent::readWeather( manager, _snowValue ) );
        const bool    bFalling      = precipitation > 0.0f || snowfall > 0.0f;
        bool          bSheltered    = false;
        if ( bFalling && _shelterDistance > 0.0f )
        {
            // 광선은 프레임마다 쏘지 않는다: 발이 조금 움직이거나 잠깐이면 직전 판정을 쓴다(움직이는 지붕도 이 간격 안에 따라온다).
            _shelterAge += Duration::fromSeconds( seconds );
            const bool bStale = _bShelterKnown == SW_FALSE || _shelterAge >= CharacterWetnessComponentInternal::kShelterRecastInterval || float3::getDistanceSquared( _shelterProbedFeet, feet ) >= CharacterWetnessComponentInternal::kShelterRecastMoveSquared;
            if ( bStale )
            {
                _bSheltered        = WeatherShelter::isSheltered( manager, feet + float3{ 0.0f, _bodyHeight, 0.0f }, _shelterDistance, owner.getObjectID() ) ? SW_TRUE : SW_FALSE;
                _bShelterKnown     = SW_TRUE;
                _shelterProbedFeet = feet;
                _shelterAge        = Duration::zero();
            }
            bSheltered = _bSheltered == SW_TRUE;
        }
        else
        {
            _bShelterKnown = SW_FALSE; // 비가 멎으면 다음 비는 새로 쏜다
        }
        _rainExposure = bSheltered ? 0.0f : precipitation;

        // 눈: 쌓임 - 체온 녹음(녹은 만큼 젖는다) - 빠른 이동의 털림.
        const float32 speed = _bHasLastFeet == SW_TRUE ? ( feet - _lastFeet ).getLength() / seconds : 0.0f;
        _lastFeet           = feet;
        _bHasLastFeet       = SW_TRUE;
        const float32 snow  = state.computeMaxValue( _snowChannel );
        const float32 melt  = MathUtil::min( snow, _snowMeltPerSecond * seconds );
        const float32 shake = speed > _snowShakeSpeed ? _snowShakePerSecond * seconds : 0.0f;
        const float32 fall  = bSheltered ? 0.0f : snowfall * _snowPerSecond * seconds;
        const bool    bSnow = fall > 0.0f || snow > 0.0f;
        if ( bSnow && state.addAllRegionsValue( _snowChannel, fall - melt - shake ) == false )
        {
            SW_LOG_ERROR_ONCE_ID( "CharacterWetness.SnowChannelUnknown", "'%#': snow channel '%#' is not in the appearance surface channels - snow does not settle",
                                  owner.getName().c_str(), _snowChannel.c_str() );
        }

        const float32 wetGain = ( _rainExposure * _rainWetPerSecond + _submersion * _immersionWetPerSecond ) * seconds + melt;
        if ( wetGain > 0.0f )
        {
            if ( state.addAllRegionsValue( _wetChannel, wetGain ) == false )
            {
                SW_LOG_ERROR_ONCE_ID( "CharacterWetness.WetChannelUnknown", "'%#': wet channel '%#' is not in the appearance surface channels - nothing gets wet", owner.getName().c_str(),
                                      _wetChannel.c_str() );
            }
        }
        state.applyWater( seconds, _submersion );
    }
} // namespace sw
