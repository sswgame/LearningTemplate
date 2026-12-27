#include "pch.h"

#include "Engine/UI/Binding/UIBindingConverterRegistrySubsystem.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"

namespace sw
{
    namespace
    {
        struct UIBindingConverterRegistrySubsystemInternal
        {
            /** @brief 비율 → 백분율 배수입니다(Percent 변환기). */
            static constexpr float64 kPercentScale = 100.0;

            /** @brief 0..1 비율을 "75%" 로 씁니다(반올림). */
            [[nodiscard]] static bool convertPercent( const UIBindingValue& in, UIBindingValue& outValue )
            {
                utf8 arrBuffer[constant::buffer::kMax64];
                StringUtil::formatNumber( arrBuffer, sizeof( arrBuffer ), MathUtil::roundToInt<int64>( in.toNumber() * kPercentScale ) );
                fixed_string<constant::buffer::kMax64> text;
                formatTruncated( text, "%#%%", static_cast<const utf8*>( arrBuffer ) );
                outValue = UIBindingValue::makeText( text );
                return true;
            }

            [[nodiscard]] static bool convertInvert( const UIBindingValue& in, UIBindingValue& outValue )
            {
                outValue = UIBindingValue::makeBool( in.toBool() == false );
                return true;
            }

            [[nodiscard]] static bool convertNotEmpty( const UIBindingValue& in, UIBindingValue& outValue )
            {
                outValue = UIBindingValue::makeBool( in.toText().empty() == false );
                return true;
            }

            [[nodiscard]] static bool convertIsZero( const UIBindingValue& in, UIBindingValue& outValue )
            {
                outValue = UIBindingValue::makeBool( in.toNumber() == 0.0 );
                return true;
            }

            /** @brief 초를 "m:ss" 로 씁니다(음수는 0 이고, 소수는 올립니다. 카운트다운이 0 에 닿기 전까지 1 을 보여 줍니다). */
            [[nodiscard]] static bool convertSeconds( const UIBindingValue& in, UIBindingValue& outValue )
            {
                const int64 totalSeconds = MathUtil::roundToIntClamped<int64>( MathUtil::ceil( MathUtil::max( 0.0, in.toNumber() ) ) );
                const int64 minutes      = totalSeconds / constant::time::kSecondsPerMinute;
                const int64 seconds      = totalSeconds % constant::time::kSecondsPerMinute;
                utf8        arrMinuteText[constant::buffer::kMax32];
                utf8        arrSecondText[constant::buffer::kMax32];
                StringUtil::formatNumber( arrMinuteText, sizeof( arrMinuteText ), minutes );
                StringUtil::formatNumber( arrSecondText, sizeof( arrSecondText ), seconds );
                fixed_string<constant::buffer::kMax64> text;
                formatTruncated( text, "%#%#%#", static_cast<const utf8*>( arrMinuteText ), seconds < StringUtil::kDecimalBase ? ":0" : ":", static_cast<const utf8*>( arrSecondText ) );
                outValue = UIBindingValue::makeText( text );
                return true;
            }
        };
    } // namespace

    UIBindingConverterRegistrySubsystem::UIBindingConverterRegistrySubsystem()
        : _registry{ kSubsystemName, RegistrationOrder::Insertion, TextCase::IgnoreCase }
    {
        registerEngineConverters();
    }

    void UIBindingConverterRegistrySubsystem::registerEngineConverters()
    {
        using Internal                                = UIBindingConverterRegistrySubsystemInternal;
        const UIBindingConverter arrEngineConverter[] = {
            UIBindingConverter{ "Percent",  &Internal::convertPercent, ReflectBuiltinKind::Number, ReflectBuiltinKind::Text},
            UIBindingConverter{  "Invert",   &Internal::convertInvert,   ReflectBuiltinKind::Bool, ReflectBuiltinKind::Bool},
            UIBindingConverter{"NotEmpty", &Internal::convertNotEmpty,   ReflectBuiltinKind::Text, ReflectBuiltinKind::Bool},
            UIBindingConverter{  "IsZero",   &Internal::convertIsZero, ReflectBuiltinKind::Number, ReflectBuiltinKind::Bool},
            UIBindingConverter{ "Seconds",  &Internal::convertSeconds, ReflectBuiltinKind::Number, ReflectBuiltinKind::Text},
        };
        for ( const UIBindingConverter& converter : arrEngineConverter )
        {
            (void)_registry.addOwnedLogged( make_unique<UIBindingConverter>( converter ), "UI binding converter", converter._name.view() ); // 빈 표의 엔진 이름이다 — 겹치면 위 등록이 오류로 알린다
        }
    }

    Subscription UIBindingConverterRegistrySubsystem::registerConverter( const UIBindingConverter& converter )
    {
        return _registry.addOverride( make_unique<UIBindingConverter>( converter ), "UI binding converter", converter._name.view() );
    }

    const UIBindingConverter* UIBindingConverterRegistrySubsystem::findConverter( const hashed_string& name ) const
    {
        const UIBindingConverter* pConverter = _registry.findByName( name.view() );
        return ( pConverter != nullptr && pConverter->_pConvert != nullptr ) ? pConverter : nullptr; // 함수 없이 올린 변환기는 없는 것으로 본다
    }

    // 화면 스택(`UISubsystem`)이 변환기 표에 의존한다.
    SW_ENGINE_SUBSYSTEM_SLOT( UIBindingConverterRegistrySubsystem );
    SW_ENGINE_SUBSYSTEM( UIBindingConverterRegistrySubsystem, Startup, engine::kDefaultSubsystemFactory );
} // namespace sw
