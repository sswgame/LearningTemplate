#include "pch.h"

#include "Foundation/Reflection/PropertyRoleUtil.h"

#include "Core/Math/Color.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/Radians.h"
#include "Core/Math/VectorMath.h"

#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectValueBinding.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct PropertyRoleUtilInternal
        {
            /**
             * @brief 정수 둘 사이를 섞습니다(반올림).
             * @details float64 가 두 값을 정확히 담으면(32 비트 이하 정수 전부, 64 비트는 ±2^53 안) 값을 실수로 섞어 반올림한다. 형식 범위를 벗어나는 보외는 끝에서 자른다
             *          (범위 밖 실수의 정수 변환은 정의되지 않는다).
             *          그보다 큰 64 비트 정수는 실수로 바꾸는 순간 값이 바뀐다 — @p alpha 0 에서도 @p from 이 아닌 값이 나왔고, uint64 끝 가까이는 변환이 범위를 넘었다.
             *          이때는 끝점(@p alpha 0 이하 · 1 이상)을 그 값 그대로 돌려주고, 사이는 두 값의 차이만 실수로 곱해 정수로 더한다.
             */
            template <typename T>
            static T blendInteger( const T from, const T to, const float32 alpha )
            {
                if ( MathUtil::isFinite( alpha ) == false )
                    return from;

                constexpr float64 kExactLimit = 9007199254740992.0; // 2^53 — 이 아래의 정수는 float64 가 정확히 담는다
                const float64     fromValue   = static_cast<float64>( from );
                const float64     toValue     = static_cast<float64>( to );
                const bool        bExact      = -kExactLimit < fromValue && fromValue < kExactLimit && -kExactLimit < toValue && toValue < kExactLimit;
                if ( bExact )
                {
                    const float64 mixed = MathUtil::lerpDelta( fromValue, toValue, static_cast<float64>( alpha ) );
                    return MathUtil::roundToIntClamped<T>( mixed, std::numeric_limits<T>::min(), std::numeric_limits<T>::max() );
                }

                if ( alpha <= 0.0f )
                    return from;
                if ( alpha >= 1.0f )
                    return to;
                using TUnsigned            = std::make_unsigned_t<T>;
                const bool      bAscending = from < to;
                const TUnsigned low        = static_cast<TUnsigned>( bAscending ? from : to );
                const TUnsigned high       = static_cast<TUnsigned>( bAscending ? to : from );
                const TUnsigned span       = static_cast<TUnsigned>( high - low ); // 부호 있는 형식의 최솟값 → 최댓값도 부호 없는 뺄셈에서는 넘치지 않는다
                const float64   scaled     = static_cast<float64>( span ) * static_cast<float64>( alpha ) + 0.5;
                // 반올림으로 차이를 넘으면 차이로 자른다(uint64 끝을 넘는 실수의 정수 변환은 정의되지 않는다)
                const TUnsigned step  = scaled >= static_cast<float64>( span ) ? span : static_cast<TUnsigned>( scaled );
                const TUnsigned start = static_cast<TUnsigned>( from );
                return static_cast<T>( bAscending ? static_cast<TUnsigned>( start + step ) : static_cast<TUnsigned>( start - step ) );
            }

            /** @brief 두 값 사이를 섞습니다. 정수는 반올림합니다. 섞을 수 없는 타입은 false 입니다. */
            template <typename T>
            static bool blend( const void* pFrom, const void* pTo, const float32 alpha, void* pOut )
            {
                const T& from     = *static_cast<const T*>( pFrom );
                const T& to       = *static_cast<const T*>( pTo );
                T&       outValue = *static_cast<T*>( pOut );
                // bool 은 Interp 역할이 없어 `pickBlend` 가 이 함수를 인스턴스화하지 않는다
                if constexpr ( std::is_floating_point_v<T> )
                    outValue = MathUtil::lerpDelta( from, to, static_cast<T>( alpha ) );
                else if constexpr ( std::is_integral_v<T> )
                    outValue = blendInteger( from, to, alpha );
                else if constexpr ( std::is_same_v<T, quaternion> )
                    outValue = quaternion::slerp( from, to, alpha );
                else if constexpr ( std::is_same_v<T, Radians> )
                    outValue = from + ( to - from ) * alpha; // 감지 않는 직선 보간이다 — float32 각 칸이던 때와 같은 값(키가 정한 경로를 따른다)
                else
                    outValue = T::lerp( from, to, alpha );
                return true;
            }

            using BlendFunction = bool ( * )( const void* pFrom, const void* pTo, float32 alpha, void* pOut );

            /** @brief Interp 역할 줄이면 그 타입의 섞기, 아니면 nullptr 입니다. 섞지 않는 타입(글 · 핸들)은 `blend<T>` 를 인스턴스화하지 않는다. */
            template <typename T, bool bInterp>
            static constexpr BlendFunction pickBlend()
            {
                if constexpr ( bInterp )
                    return &blend<T>;
                else
                    return nullptr;
            }

            /** @brief 섞을 수 있는 내장 타입이면 그 함수, 아니면 nullptr 입니다. 목록은 `ReflectBuiltins.xxx` 의 Interp 역할 하나다(파서의 `PROPERTY( Interp )` 검사와 같은 칸). */
            static BlendFunction findBlend( const PropertyInfo& prop, const TypeRegistry& registry )
            {
                static constexpr BlendFunction kArrBlend[] = {
#define SW_REFLECT_BUILTIN_TYPE( Canon, CppType, ... ) pickBlend<CppType, ReflectBuiltinTraitTable::get( ReflectBuiltinIndex::k##Canon ).hasRole( ReflectBuiltinRole::Interp )>(),
#include "Core/ReflectionSchema/ReflectBuiltins.xxx"
#undef SW_REFLECT_BUILTIN_TYPE
                };
                static_assert( SW_COUNT_OF( kArrBlend ) == static_cast<size_t>( ReflectBuiltinIndex::kCount ), "kArrBlend must have one row per ReflectBuiltins.xxx type" );
                if ( prop._bIsContainer == SW_TRUE || prop._bIsBitField == SW_TRUE )
                    return nullptr;
                const ReflectBuiltinIndex builtinIndex = prop.resolveValueTypes( registry )._builtinIndex;
                return builtinIndex < ReflectBuiltinIndex::kCount ? kArrBlend[static_cast<size_t>( builtinIndex )] : nullptr;
            }

            /** @brief @p type 의 프로퍼티(기반 포함) 가운데 @p isWanted 가 참인 것을 모읍니다. 역할 깃발이 비트필드라 멤버 포인터 대신 술어를 받는다. */
            template <typename TPredicate>
            static void collectProperties( const TypeInfo& type, vector<const PropertyInfo*>& outListProperty, TPredicate&& isWanted )
            {
                outListProperty.clear();
                for ( const PropertyInfo& prop : type.getProperties() )
                {
                    if ( isWanted( *prop._metadata ) )
                        outListProperty.push_back( &prop );
                }
            }
        };
    } // namespace

    void PropertyRoleUtil::collectReplicatedProperties( const TypeInfo& type, vector<const PropertyInfo*>& outListProperty )
    {
        PropertyRoleUtilInternal::collectProperties( type, outListProperty, []( const PropertyMetadata& metadata )
        { return metadata.hasFlag( PropertyMetadataFlag::kReplicated ); } );
    }

    bool PropertyRoleUtil::callRepNotify( const PropertyInfo& prop, const MutableObjectAddress instance, const ValueAddress oldValue )
    {
        if ( prop._pRepNotify == nullptr || instance.get() == nullptr )
            return false;
        prop._pRepNotify( instance.get(), oldValue.get() );
        return true;
    }

    bool PropertyRoleUtil::applyInterpolated( const PropertyInfo& prop, const MutableObjectAddress instance, const ValueAddress from, const ValueAddress to, const float32 alpha,
                                              const TypeRegistry& registry )
    {
        const PropertyRoleUtilInternal::BlendFunction pBlend            = PropertyRoleUtilInternal::findBlend( prop, registry );
        const bool                                    bBlendUnavailable = pBlend == nullptr || instance.get() == nullptr || from.get() == nullptr || to.get() == nullptr;
        if ( bBlendUnavailable )
            return false;
        return pBlend( from.get(), to.get(), alpha, prop.getRawPointer( instance.get() ) );
    }

    void PropertyRoleUtil::blendProperties( const TypeInfo& type, const ObjectAddress from, const ObjectAddress to, const float32 alpha, const MutableObjectAddress out,
                                            const TypeRegistry& registry )
    {
        for ( const PropertyInfo& prop : type.getProperties() )
        {
            const PropertyRoleUtilInternal::BlendFunction pBlend = PropertyRoleUtilInternal::findBlend( prop, registry );
            if ( pBlend != nullptr )
                (void)pBlend( prop.getRawPointer( from.get() ), prop.getRawPointer( to.get() ), alpha, prop.getRawPointer( out.get() ) );
        }
    }

    const TypeInfo& PropertyRoleUtil::requireType( const TypeInfo* pType )
    {
        if ( pType == nullptr )
            reportFatalError( "PropertyRoleUtil::blendValues: the value type is not registered with reflection" );
        return *pType;
    }
} // namespace sw
