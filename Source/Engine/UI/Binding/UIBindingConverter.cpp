#include "pch.h"

#include "Engine/UI/Binding/UIBindingConverter.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

namespace sw
{
    namespace
    {
        struct UIBindingConverterInternal
        {
            /** @brief 0..1 비율을 "75%" 로 씁니다(반올림). */
            [[nodiscard]] static bool convertPercent( const UIBindingValue& in, UIBindingValue& outValue )
            {
                utf8 arrBuffer[constant::buffer::kMax64];
                StringUtil::formatNumber( arrBuffer, sizeof( arrBuffer ), MathUtil::roundToInt<int64>( in.toNumber() * constant::ratio::kPercent<float64> ) );
                fixed_string<constant::buffer::kMax64> text;
                formatstring( text, "%#%%", static_cast<const utf8*>( arrBuffer ) );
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
                formatstring( text, "%#%#%#", static_cast<const utf8*>( arrMinuteText ), seconds < StringUtil::kDecimalBase ? ":0" : ":", static_cast<const utf8*>( arrSecondText ) );
                outValue = UIBindingValue::makeText( text );
                return true;
            }
        };

        SW_STATIC_REGISTRATION( uiBindingConverter, UIBindingConverter, UIBindingConverterAutoRegister, Percent, "Percent", &UIBindingConverterInternal::convertPercent, ReflectBuiltinType::Number, ReflectBuiltinType::Text );
        SW_STATIC_REGISTRATION( uiBindingConverter, UIBindingConverter, UIBindingConverterAutoRegister, Invert, "Invert", &UIBindingConverterInternal::convertInvert, ReflectBuiltinType::Bool, ReflectBuiltinType::Bool );
        SW_STATIC_REGISTRATION( uiBindingConverter, UIBindingConverter, UIBindingConverterAutoRegister, NotEmpty, "NotEmpty", &UIBindingConverterInternal::convertNotEmpty, ReflectBuiltinType::Text, ReflectBuiltinType::Bool );
        SW_STATIC_REGISTRATION( uiBindingConverter, UIBindingConverter, UIBindingConverterAutoRegister, IsZero, "IsZero", &UIBindingConverterInternal::convertIsZero, ReflectBuiltinType::Number, ReflectBuiltinType::Bool );
        SW_STATIC_REGISTRATION( uiBindingConverter, UIBindingConverter, UIBindingConverterAutoRegister, Seconds, "Seconds", &UIBindingConverterInternal::convertSeconds, ReflectBuiltinType::Number, ReflectBuiltinType::Text );
    } // namespace

    SW_DEFINE_REGISTRATION_LIST( UIBindingConverter::getEntries, const UIBindingConverter, "UIBindingConverterRegistry", RegistrationOrder::ByOrderThenName, TextCase::IgnoreCase )
} // namespace sw
