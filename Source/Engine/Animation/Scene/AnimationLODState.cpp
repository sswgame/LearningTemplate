#include "pch.h"

#include "Engine/Animation/Scene/AnimationLODState.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/Frustum.h"
#include "Core/Math/MathUtil.h"
#include "Core/Time/Duration.h"

#include "Engine/Animation/Skeletal/SkeletonBoneLOD.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/System/Config/EngineDefaultSettings.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        constexpr uint32 kMaxLODGrade = 255u; ///< 등급 칸은 uint8 이다
    } // namespace

    bool AnimationLODSettings::loadFromAsset( const AssetID& assetID )
    {
        return ReflectedXMLFile::loadAsset( assetID, *this );
    }

    // 첫 쓰임은 플레이 프레임의 LOD 판정이다. 거기서 읽으면 게임 스레드가 디스크를 기다린다.
    const AnimationLODSettings& AnimationLODSettings::getLoaded( const EngineDefaultAssetsSubsystem& startup )
    {
        return startup.getSettings<EngineDefaultSettings<AnimationLODSettings, &EngineDefaultAssets::_animationLODSettings>>();
    }

    void AnimationLODSettings::validate( ValidationContext& context ) const
    {
        if ( _listRateLevel.empty() )
        {
            context.addError( "AnimationLOD.AnimationLODSettingsListRateLevel", "'_listRateLevel' must be a non-empty array" );
            return;
        }
        for ( size_t levelIndex = 1; levelIndex < _listRateLevel.size(); ++levelIndex )
        {
            if ( _listRateLevel[levelIndex]._minScreenSize >= _listRateLevel[levelIndex - 1]._minScreenSize )
            {
                context.addError( "AnimationLOD.AnimationLODSettingsRate", "rate level %# _minScreenSize must be smaller than the previous level's", levelIndex );
                return;
            }
        }
        if ( _listRateLevel.back()._minScreenSize > 0.0f )
        {
            context.addError( "AnimationLOD.AnimationLODSettingsLast", "the last rate level must have _minScreenSize 0" );
            return;
        }
        if ( _budget > Duration::zero() && _meshCostMicroseconds <= 0.0f )
        {
            context.addError( "AnimationLOD.AnimationLODSettingsBudgetMilliseconds", "_budget is set but _meshCostMicroseconds is not - the budget needs a modelled skeletalMesh cost" );
            return;
        }
    }

    uint32 AnimationLODSettings::selectRateLevel( float32 screenSize ) const
    {
        for ( uint32 levelIndex = 0; levelIndex < static_cast<uint32>( _listRateLevel.size() ); ++levelIndex )
        {
            if ( screenSize >= _listRateLevel[levelIndex]._minScreenSize )
                return levelIndex;
        }
        return _listRateLevel.empty() ? 0u : static_cast<uint32>( _listRateLevel.size() - 1 );
    }

    float32 AnimationLODState::allocateBudget( AnimationBudgetItem* pItem, uint32 itemCount, float32 costPerEvaluationMicroseconds, Duration budget,
                                               uint32 maxUpdateRateDivisor )
    {
        const float32 budgetMicroseconds = static_cast<float32>( budget.toKeyUnit( constant::time::kNanosecondsPerMicrosecond ) ); // 비용 모형이 마이크로초 실수다
        float32       expected           = 0.0f;
        for ( uint32 itemIndex = 0; itemIndex < itemCount; ++itemIndex )
        {
            expected += costPerEvaluationMicroseconds / static_cast<float32>( MathUtil::max( pItem[itemIndex]._updateRateDivisor, 1u ) );
        }
        const bool bThrottleNotNeeded = budgetMicroseconds <= 0.0f || expected <= budgetMicroseconds || costPerEvaluationMicroseconds <= 0.0f;
        if ( bThrottleNotNeeded )
            return expected;

        // 덜 중요한 것부터 — 같으면 앞의 것(등록 순서)이 먼저 늘어난다(결정적).
        vector<uint32> listOrder( itemCount );
        for ( uint32 itemIndex = 0; itemIndex < itemCount; ++itemIndex )
        {
            listOrder[itemIndex] = itemIndex;
        }
        VectorUtil::sort<SortStability::Stable>( listOrder, [pItem]( uint32 left, uint32 right )
        { return pItem[left]._significance < pItem[right]._significance; } );
        const uint32 maxDivisor = MathUtil::max( maxUpdateRateDivisor, 1u );
        for ( const uint32 itemIndex : listOrder )
        {
            AnimationBudgetItem& item = pItem[itemIndex];
            while ( expected > budgetMicroseconds && item._updateRateDivisor < maxDivisor )
            {
                const uint32 doubled = MathUtil::min( MathUtil::max( item._updateRateDivisor, 1u ) * 2u, maxDivisor );
                expected -= costPerEvaluationMicroseconds / static_cast<float32>( MathUtil::max( item._updateRateDivisor, 1u ) );
                expected += costPerEvaluationMicroseconds / static_cast<float32>( doubled );
                item._updateRateDivisor = doubled;
            }
            if ( expected <= budgetMicroseconds )
                break;
        }
        return expected;
    }

    AnimationLODState AnimationLODState::makeState( const AnimationLODSettings& settings, float32 screenSize, bool bVisible, const SkeletonBoneLOD* pBoneLOD )
    {
        AnimationLODState state{};
        state._bVisible     = bVisible ? SW_TRUE : SW_FALSE;
        state._screenSize   = bVisible ? screenSize : 0.0f;
        state._significance = state._screenSize;
        state._nodeFade     = settings._nodeFade;
        if ( settings._listRateLevel.empty() == false )
        {
            const uint32                 levelIndex = settings.selectRateLevel( state._screenSize );
            const AnimationLODRateLevel& level      = settings._listRateLevel[levelIndex];
            state._rateLevel                        = static_cast<uint8>( levelIndex );
            state._lodGrade                         = static_cast<uint8>( levelIndex );
            state._updateRateDivisor                = level._updateRateDivisor;
            state._bInterpolate                     = level._bInterpolate ? SW_TRUE : SW_FALSE;
        }
        if ( bVisible == false )
        {
            // 화면 밖은 화면 크기가 없다 — 가장 먼 단계를 고르면 판정 캐릭터의 소켓이 끝 본 · 꺼진 IK 로 틀리고, 접힌 블렌드 스페이스가 루트 모션 · 알림을 바꾼다.
            state._updateRateDivisor = MathUtil::max( settings._offscreenUpdateRateDivisor, 1u );
            state._bInterpolate      = SW_FALSE;
            state._rateLevel         = 0;
            state._lodGrade          = 0;
        }
        else if ( pBoneLOD != nullptr )
        {
            state._boneLODLevel = static_cast<uint8>( pBoneLOD->selectLevel( state._screenSize ) );
        }
        state._bVertexAnimation = ( settings._vertexAnimationScreenSize > 0.0f && state._screenSize < settings._vertexAnimationScreenSize ) ? SW_TRUE : SW_FALSE;
        return state;
    }

    void AnimationLODState::applyBudgetDivisor( uint32 budgetedDivisor )
    {
        // 예산이 늘린 주기는 보간을 켠다 — 덜 중요한 유닛이 뚝뚝 끊기지 않게(언리얼 예산 배분기의 보간과 같은 자리).
        uint32 divisor = MathUtil::max( _updateRateDivisor, 1u );
        if ( budgetedDivisor > divisor )
            _bInterpolate = SW_TRUE;
        uint32 grade = _lodGrade;
        for ( ; divisor < budgetedDivisor; divisor *= 2u )
        {
            ++grade;
        }
        _lodGrade          = static_cast<uint8>( MathUtil::min( grade, kMaxLODGrade ) );
        _updateRateDivisor = budgetedDivisor;
    }

    void AnimationLODFade::update( bool bOn, float32 deltaSeconds, Duration fadeSeconds )
    {
        const float32 target = bOn ? 1.0f : 0.0f;
        if ( fadeSeconds <= Duration::zero() )
        {
            _weight = target;
            return;
        }
        const float32 step = MathUtil::max( deltaSeconds, 0.0f ) / fadeSeconds.toSecondsFloat32(); // 가중치 누적이 deltaTime(float) 걸음이라 여기서 초로 바꾼다
        _weight            = bOn ? MathUtil::min( _weight + step, target ) : MathUtil::max( _weight - step, target );
    }

    /** @brief 애니메이션 LOD 표 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 파일을 읽는다). */
    SW_ASSET_TYPE( AnimationLOD, AssetTypeDesc::makeDataFile( "animationlod", AssetTypeDesc::PathRule{ {}, {}, "/animation/animation_lod.xml" }, AssetTypeLoader::of<AnimationLODSettings>() ) );
} // namespace sw
