#include "pch.h"

#include "Engine/Rendering/Graphics/View/PostProcessSettings.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/Material/Material.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/PropertyRoleUtil.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct PostProcessSettingsInternal
        {
            /** @brief @p pValue 가 @p value 칸이면 반을 넘을 때 @p targetValue 로 바꾸고 true 입니다(섞을 수 없는 칸). 다른 칸이면 손대지 않고 false 입니다. */
            template <typename T>
            static bool switchAtHalf( const void* pValue, T& value, const T& targetValue, float32 alpha )
            {
                if ( pValue != &value )
                    return false;
                if ( alpha >= 0.5f )
                    value = targetValue;
                return true;
            }
        };
    } // namespace

    PostProcessBlendable::PostProcessBlendable() = default;

    bool PostProcessBlendable::isSameSlot( const PostProcessBlendable& other ) const
    {
        // 빈 참조끼리는 같지 않다 — 빈 항목은 섞지 않는다.
        return _location == other._location && _materialPath.empty() == false && _materialPath == other._materialPath;
    }

    void PostProcessBlendable::blendList( vector<PostProcessBlendable>& inoutList, const vector<PostProcessBlendable>& listTarget, float32 alpha, bool bFadeMissing )
    {
        const float32 clamped = MathUtil::saturate( alpha );
        // 아래 목록에만 있는 항목 — 볼륨은 그대로 두고(더하기만), 포즈 블렌드는 넘어가는 만큼 줄인다.
        if ( bFadeMissing )
        {
            for ( PostProcessBlendable& entry : inoutList )
            {
                const bool bInTarget = ContainerUtil::containsIf( listTarget, [&entry]( const PostProcessBlendable& other )
                { return entry.isSameSlot( other ); } );
                if ( bInTarget == false )
                    entry._weight *= 1.0f - clamped;
            }
        }
        // 위 목록의 항목 — 같은 (경로, 자리) 는 무게를 섞고, 없으면 무게 0 에서 섞여 들어온다.
        for ( const PostProcessBlendable& other : listTarget )
        {
            if ( other._materialPath.empty() )
                continue;
            PostProcessBlendable* const pExisting = VectorUtil::findIf( inoutList, [&other]( const PostProcessBlendable& entry )
            { return entry.isSameSlot( other ); } );
            if ( pExisting != nullptr )
            {
                pExisting->_weight = MathUtil::lerp( pExisting->_weight, other._weight, clamped );
                continue;
            }
            PostProcessBlendable added = other;
            added._weight              = other._weight * clamped;
            inoutList.push_back( std::move( added ) );
        }
        // 무게가 없는 항목은 지운다 — 그리지 않는 항목이 프레임마다 쌓이지 않게.
        VectorUtil::removeIf( inoutList, []( const PostProcessBlendable& entry )
        { return entry._weight <= 0.0f; } );
    }

    PostProcessSettings PostProcessSettings::blend( const PostProcessSettings& from, const PostProcessSettings& to, float32 weight )
    {
        PostProcessSettings values = from;
        blendAll( values, to, weight );
        // 포즈 블렌드는 다른 카메라로 넘어간다 — 앞 카메라에만 있던 머티리얼도 넘어가는 만큼 사라진다(볼륨 섞기는 더하기만 한다).
        values._listBlendable = from._listBlendable;
        PostProcessBlendable::blendList( values._listBlendable, to._listBlendable, weight, true );
        return values;
    }

    void PostProcessSettings::blendColorGradingLUT( PostProcessSettings& inoutValues, const DataPath& target, float32 alpha )
    {
        // 읽지 않은 칸(빈 경로)은 항등 LUT 다 — 빈 칸끼리도 같은 LUT 다.
        const auto isSameLUT = []( const DataPath& lhs, const DataPath& rhs )
        { return lhs.isSet() == rhs.isSet() && ( lhs.isSet() == false || lhs == string_view( rhs.get() ) ); };
        constexpr float32 kMinLUTWeight = 1.0e-4f; // 이보다 가벼운 LUT 는 버린다(읽기 둘을 아낀다)
        const float32     a             = MathUtil::saturate( alpha );
        const float32     blend         = MathUtil::saturate( inoutValues._colorGradingLUTBlendWeight );
        const bool        bHasBlend     = blend > 0.0f;
        // 섞은 뒤의 세 무게 — 첫 LUT · 둘째 LUT · 목표(합 1).
        float32 firstWeight  = ( 1.0f - blend ) * ( 1.0f - a );
        float32 secondWeight = blend * ( 1.0f - a );
        if ( isSameLUT( target, inoutValues._colorGradingLUT ) )
        {
            firstWeight += a;
        }
        else if ( bHasBlend && isSameLUT( target, inoutValues._colorGradingLUTBlend ) )
        {
            secondWeight += a;
        }
        else if ( bHasBlend == false )
        {
            inoutValues._colorGradingLUTBlend = target;
            secondWeight                      = a;
        }
        else if ( a > MathUtil::min( firstWeight, secondWeight ) )
        {
            // 셋째 LUT — 가장 가벼운 것을 버린다(목표가 가장 가벼우면 짝 그대로 다시 정규화).
            if ( firstWeight < secondWeight )
            {
                inoutValues._colorGradingLUT = inoutValues._colorGradingLUTBlend;
                firstWeight                  = secondWeight;
            }
            inoutValues._colorGradingLUTBlend = target;
            secondWeight                      = a;
        }
        const float32 total  = firstWeight + secondWeight;
        float32       weight = total > 0.0f ? secondWeight / total : 0.0f;
        if ( weight >= 1.0f - kMinLUTWeight )
        {
            inoutValues._colorGradingLUT = inoutValues._colorGradingLUTBlend;
            weight                       = 0.0f;
        }
        if ( weight <= kMinLUTWeight )
        {
            inoutValues._colorGradingLUTBlend = DataPath{};
            weight                            = 0.0f;
        }
        inoutValues._colorGradingLUTBlendWeight = weight;
    }

    void PostProcessSettings::blendProperty( PostProcessSettings& inoutValues, const PostProcessSettings& target, const PropertyInfo& prop, float32 alpha, const TypeRegistry& registry )
    {
        void* pValue = prop.getRawPointer( static_cast<void*>( &inoutValues ) );
        // 레터박스 0 은 "없음" 이라 0 과 비율 사이를 섞으면 막대가 화면 밖에서 들어온다 — 양쪽에 있을 때만 섞고 아니면 투영처럼 절반에서 바꾼다.
        if ( pValue == &inoutValues._letterboxAspectRatio )
        {
            const bool bBoth                  = inoutValues._letterboxAspectRatio > 0.0f && target._letterboxAspectRatio > 0.0f;
            inoutValues._letterboxAspectRatio = bBoth ? MathUtil::lerp( inoutValues._letterboxAspectRatio, target._letterboxAspectRatio, alpha )
                                                      : ( alpha < 0.5f ? inoutValues._letterboxAspectRatio : target._letterboxAspectRatio );
            return;
        }
        // 후처리 머티리얼 목록은 항목마다 무게를 섞는다(볼륨은 더하기만 — 아래 목록의 항목은 그대로 남는다).
        if ( pValue == &inoutValues._listBlendable )
        {
            PostProcessBlendable::blendList( inoutValues._listBlendable, target._listBlendable, alpha, false );
            return;
        }
        // 컬러 그레이딩 LUT 는 두 장을 무게로 섞는다(언리얼 CombineLUTs 와 같은 셈 — blendColorGradingLUT).
        if ( pValue == &inoutValues._colorGradingLUT )
        {
            blendColorGradingLUT( inoutValues, target._colorGradingLUT, alpha );
            return;
        }
        // 먼지 마스크 경로와 톤 곡선 종류는 섞을 수 없어 절반에서 바꾼다(언리얼도 먼지 텍스처는 섞지 않고 바꾼다).
        const bool bSwitched = PostProcessSettingsInternal::switchAtHalf( pValue, inoutValues._bloomDirtMask, target._bloomDirtMask, alpha ) || PostProcessSettingsInternal::switchAtHalf( pValue, inoutValues._toneCurve, target._toneCurve, alpha );
        if ( bSwitched )
            return;
        // 섞는 함수는 from 을 값으로 읽은 뒤 쓴다 — from 과 결과가 같은 주소여도 된다.
        [[maybe_unused]] const bool bBlended = PropertyRoleUtil::applyInterpolated( prop, MutableObjectAddress( &inoutValues ), ValueAddress( pValue ), ValueAddress( prop.getRawPointer( static_cast<const void*>( &target ) ) ), alpha, registry );
        SW_ASSERT( bBlended ); // 섞을 수 없는 칸은 위에서 주소로 골라 따로 다룬다 — 새 칸 형식이면 여기에 줄을 더한다
    }

    void PostProcessSettings::blendAll( PostProcessSettings& inoutValues, const PostProcessSettings& target, float32 weight )
    {
        const TypeRegistry& registry = engine::EngineScopeUtil::getSubsystem<TypeRegistry>();
        const float32       alpha    = MathUtil::saturate( weight );
        for ( const PropertyInfo& prop : PostProcessSettings::StaticType()->getProperties() )
        {
            blendProperty( inoutValues, target, prop, alpha, registry );
        }
    }

    void PostProcessSettings::blendOverrides( PostProcessSettings& inoutValues, const PostProcessSettings& target, const vector<hashed_string>& listOverride, float32 weight )
    {
        const TypeInfo&     type     = *PostProcessSettings::StaticType();
        const TypeRegistry& registry = engine::EngineScopeUtil::getSubsystem<TypeRegistry>();
        const float32       alpha    = MathUtil::saturate( weight );
        for ( auto it = listOverride.begin(); it != listOverride.end(); ++it )
        {
            // 두 번 적은 칸을 두 번 섞으면 무게가 늘어난다 — 앞에 나온 이름은 건너뛴다(볼륨이 켜는 칸은 몇 개라 훑는다).
            if ( it->empty() || std::find( listOverride.begin(), it, *it ) != it )
                continue;
            const PropertyInfo* pProp = type.findProperty( *it );
            if ( pProp == nullptr )
            {
                SW_LOG_ERROR_ONCE_FOR_ID( "PostProcess.UnknownOverride", it->view(), "후처리 볼륨의 덮어쓰기 '%#' 는 PostProcessSettings 의 칸이 아니라 건너뜁니다.", it->c_str() );
                continue;
            }
            blendProperty( inoutValues, target, *pProp, alpha, registry );
        }
    }
} // namespace sw
