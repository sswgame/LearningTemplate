#include "pch.h"

#include "Engine/World/Object/Component/AnimatedValue.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/Radians.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Foundation/Reflection/EnumInfo.h"
#include "Foundation/Reflection/ReflectValueBinding.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        /** @brief 섞는 모양 하나가 성분을 세고 · 읽고 · 쓰는 법입니다. 읽기 · 쓰기는 `_pFindCount` 가 0 이 아닌 타입만 받습니다. */
        struct ComponentOps
        {
            uint32 ( *_pFindCount )( ReflectBuiltinIndex builtinIndex );
            void ( *_pRead )( ReflectBuiltinIndex builtinIndex, uint32 count, const void* pValue, float32* pOutComponents );
            bool ( *_pWrite )( ReflectBuiltinIndex builtinIndex, uint32 count, void* pValue, const float32* pComponents );
            bool _bComponentsWhenSingle; ///< 성분이 하나여도 수 길(float64)이 아니라 성분 길로 읽고 씁니다.
        };

        /** @brief 모양별 성분 법입니다. 특수화가 없는 모양은 섞지 않습니다. */
        template <ReflectBuiltinLayout kLayout>
        struct LayoutComponentRule
        {
            static constexpr ComponentOps kOps{ nullptr, nullptr, nullptr, false };
        };

        template <>
        struct LayoutComponentRule<ReflectBuiltinLayout::Number>
        {
            /** @brief 정수 칸은 성분으로 섞지 않는다 — int64 · uint64 는 float32 성분을 거치면 2^24 넘는 값이 깨진다. */
            static uint32 findCount( const ReflectBuiltinIndex builtinIndex ) { return ReflectBuiltinInfo::isBuiltinInteger( builtinIndex ) ? 0 : 1; }

            static void read( const ReflectBuiltinIndex builtinIndex, const uint32 /*count*/, const void* pValue, float32* pOutComponents )
            {
                float64 number = 0.0;
                if ( ReflectBuiltinInfo::readNumber( builtinIndex, pValue, number ) )
                    pOutComponents[0] = static_cast<float32>( number );
            }

            static bool write( const ReflectBuiltinIndex builtinIndex, const uint32 /*count*/, void* pValue, const float32* pComponents )
            {
                return ReflectBuiltinInfo::writeNumber( builtinIndex, pValue, static_cast<float64>( pComponents[0] ) );
            }

            static constexpr ComponentOps kOps{ &findCount, &read, &write, false };
        };

        /** @brief 성분은 라디안으로 섞는다(키 글은 도로 읽힌다). */
        template <>
        struct LayoutComponentRule<ReflectBuiltinLayout::Angle>
        {
            static uint32 findCount( const ReflectBuiltinIndex /*builtinIndex*/ ) { return 1; }

            static void read( const ReflectBuiltinIndex /*builtinIndex*/, const uint32 /*count*/, const void* pValue, float32* pOutComponents )
            {
                pOutComponents[0] = static_cast<const Radians*>( pValue )->radians();
            }

            static bool write( const ReflectBuiltinIndex /*builtinIndex*/, const uint32 /*count*/, void* pValue, const float32* pComponents )
            {
                *static_cast<Radians*>( pValue ) = Radians::fromRadians( pComponents[0] );
                return true;
            }

            static constexpr ComponentOps kOps{ &findCount, &read, &write, true };
        };

        /** @brief f32 Layout 은 빈틈 없는 float32 성분이다(`ReflectedValue.cpp` 가 컴파일 때 본다). */
        template <>
        struct LayoutComponentRule<ReflectBuiltinLayout::Float32>
        {
            static uint32 findCount( const ReflectBuiltinIndex builtinIndex )
            {
                const uint32 count = ReflectBuiltinInfo::getBuiltinComponentCount( builtinIndex );
                return count <= AnimatedValue::kMaxChannelCount ? count : 0;
            }

            static void read( const ReflectBuiltinIndex /*builtinIndex*/, const uint32 count, const void* pValue, float32* pOutComponents )
            {
                const float32* pComponent = static_cast<const float32*>( pValue );
                for ( uint32 index = 0; index < count; ++index )
                {
                    pOutComponents[index] = pComponent[index];
                }
            }

            static bool write( const ReflectBuiltinIndex /*builtinIndex*/, const uint32 count, void* pValue, const float32* pComponents )
            {
                float32* pComponent = static_cast<float32*>( pValue );
                for ( uint32 index = 0; index < count; ++index )
                {
                    pComponent[index] = pComponents[index];
                }
                return true;
            }

            static constexpr ComponentOps kOps{ &findCount, &read, &write, false };
        };

#define SW_ANIMATED_VALUE_LAYOUT_CHECK( id, spelling, componentCount, stateForm, bInterp, bMembers, rangeType ) \
    static_assert( ( LayoutComponentRule<ReflectBuiltinLayout::id>::kOps._pFindCount != nullptr ) == bInterp,   \
                   "LayoutComponentRule must be specialized exactly for interp layouts: " #id );
        SW_REFLECT_BUILTIN_LAYOUT_LIST( SW_ANIMATED_VALUE_LAYOUT_CHECK )
#undef SW_ANIMATED_VALUE_LAYOUT_CHECK

        /** @brief `ReflectBuiltinLayout` 순서의 성분 법 표입니다(열거와 같은 목록으로 펼칩니다). */
#define SW_ANIMATED_VALUE_LAYOUT_ROW( id, spelling, componentCount, stateForm, bInterp, bMembers, rangeType ) &LayoutComponentRule<ReflectBuiltinLayout::id>::kOps,
        constexpr const ComponentOps* kLayoutComponentOps[] = { SW_REFLECT_BUILTIN_LAYOUT_LIST( SW_ANIMATED_VALUE_LAYOUT_ROW ) };
#undef SW_ANIMATED_VALUE_LAYOUT_ROW

        /** @brief 모양 @p layout 을 섞는 법입니다. 섞지 않는 모양(성분 규칙 없음 · int32 성분 · 틱)은 nullptr 입니다. */
        const ComponentOps* findComponentOps( const ReflectBuiltinLayout layout )
        {
            const ComponentOps* pOps = kLayoutComponentOps[static_cast<size_t>( layout )];
            return pOps->_pFindCount != nullptr ? pOps : nullptr;
        }

        struct AnimatedValueInternal
        {
            static const ComponentOps* findOps( const ReflectBuiltinIndex builtinIndex ) { return findComponentOps( ReflectBuiltinTraitTable::get( builtinIndex )._layout ); }

            /** @brief 경로가 닿은 잎 칸과 그 칸을 가진 객체입니다. */
            struct Leaf
            {
                const PropertyInfo* _pProperty{ nullptr };
                void*               _pOwner{ nullptr };
                const EnumInfo*     _pEnum{ nullptr };
                ReflectBuiltinIndex _builtinIndex{ ReflectBuiltinIndex::kNone };
                hashed_string       _rootName; ///< 첫 칸의 정본 이름(별칭으로 적어도)
            };

            /** @brief @p path 를 따라 잎을 찾습니다. 프레임마다 불리므로 할당하지 않습니다. */
            [[nodiscard]] static bool tryGetLeaf( const TypeInfo& type, void* pRoot, const string_view path, Leaf& outLeaf )
            {
                const TypeRegistry& registry = engine::getSubsystem<TypeRegistry>();
                const TypeInfo*     pType    = &type;
                void*               pOwner   = pRoot;
                size_t              cursor   = 0;
                string_view         segment;
                while ( StringUtil::takeToken( path, cursor, ".", StringSplitParams{}, segment ) )
                {
                    const PropertyInfo* pProperty = pType->findProperty( hashed_string( segment ) );
                    if ( pProperty == nullptr || pProperty->_bIsContainer == SW_TRUE )
                        return false;
                    if ( outLeaf._rootName.empty() )
                        outLeaf._rootName = pProperty->_name;
                    const ReflectValueTypeInfo facts = pProperty->resolveValueTypes( registry );
                    if ( cursor > path.size() )
                    {
                        outLeaf._pProperty    = pProperty;
                        outLeaf._pOwner       = pOwner;
                        outLeaf._pEnum        = facts._pEnum;
                        outLeaf._builtinIndex = facts._builtinIndex;
                        return true;
                    }
                    pType = facts.findStructType();
                    if ( pType == nullptr || pProperty->_bIsBitField == SW_TRUE )
                        return false;
                    pOwner = pProperty->getRawPointer( pOwner );
                }
                return false;
            }

            [[nodiscard]] static bool readLeaf( const Leaf& leaf, AnimatedValue& outValue )
            {
                outValue                     = AnimatedValue{};
                const PropertyInfo& property = *leaf._pProperty;
                if ( leaf._pEnum != nullptr && property._bIsBitField == SW_FALSE )
                {
                    outValue._channelArray[0] = static_cast<float64>( leaf._pEnum->readValueFromMemory( property.getRawPointer( leaf._pOwner ) ) );
                    outValue._channelCount    = 1;
                    outValue._bStep           = true;
                    return true;
                }
                const uint32 count            = property._bIsBitField == SW_TRUE ? 0 : AnimatedPropertyUtil::findInterpolatedCount( leaf._builtinIndex );
                const bool   bSingleComponent = count == 1 && findOps( leaf._builtinIndex )->_bComponentsWhenSingle;
                if ( count > 1 || bSingleComponent )
                {
                    float32 components[AnimatedValue::kMaxChannelCount]{};
                    AnimatedPropertyUtil::readComponents( leaf._builtinIndex, count, property.getRawPointer( leaf._pOwner ), components );
                    for ( uint32 index = 0; index < count; ++index )
                    {
                        outValue._channelArray[index] = static_cast<float64>( components[index] );
                    }
                    outValue._channelCount = count;
                    return true;
                }
                // 수 한 칸(정수 · 시간 길이 · bool 포함)은 float32 를 거치지 않는다 — 복원이 원래 값을 그대로 돌려놓는다.
                if ( property.readObjectNumber( leaf._builtinIndex, leaf._pOwner, outValue._channelArray[0] ) == false )
                    return false;
                outValue._channelCount = 1;
                const bool bBool       = property._bIsBitField == SW_TRUE || ReflectBuiltinInfo::getBuiltinType( leaf._builtinIndex ) == ReflectBuiltinType::Bool;
                outValue._bStep        = bBool || ReflectBuiltinInfo::isBuiltinInteger( leaf._builtinIndex );
                return true;
            }

            [[nodiscard]] static bool writeLeaf( const Leaf& leaf, const AnimatedValue& value )
            {
                AnimatedValue current{};
                if ( value._channelCount == 0 || readLeaf( leaf, current ) == false )
                    return false;
                const uint32 count = MathUtil::min( current._channelCount, value._channelCount );
                bool         bSame = true;
                for ( uint32 index = 0; index < count; ++index )
                {
                    bSame = bSame && current._channelArray[index] == value._channelArray[index];
                }
                if ( bSame )
                    return false;
                const PropertyInfo& property = *leaf._pProperty;
                if ( leaf._pEnum != nullptr && property._bIsBitField == SW_FALSE )
                {
                    const int64 raw = static_cast<int64>( value._channelArray[0] );
                    if ( leaf._pEnum->isDeclaredValue( raw ) == false )
                        return false;
                    leaf._pEnum->writeValueToMemory( property.getRawPointer( leaf._pOwner ), raw );
                    return true;
                }
                const ComponentOps* pOps             = property._bIsBitField == SW_FALSE ? findOps( leaf._builtinIndex ) : nullptr;
                const bool          bSingleComponent = pOps != nullptr && pOps->_bComponentsWhenSingle;
                if ( current._channelCount > 1 || bSingleComponent )
                {
                    float32 components[AnimatedValue::kMaxChannelCount]{};
                    for ( uint32 index = 0; index < current._channelCount; ++index )
                    {
                        components[index] = static_cast<float32>( index < count ? value._channelArray[index] : current._channelArray[index] );
                    }
                    return AnimatedPropertyUtil::writeComponents( leaf._builtinIndex, current._channelCount, property.getRawPointer( leaf._pOwner ), components );
                }
                // 그 타입이 담지 못하는 값(정수 범위 밖 · unorm 범위 밖)은 쓰지 않고 지금 값을 둔다.
                if ( property.writeObjectNumber( leaf._builtinIndex, leaf._pOwner, value._channelArray[0] ) == false )
                    return false;
                AnimatedValue written{};
                return readLeaf( leaf, written ) && written._channelArray[0] != current._channelArray[0];
            }
        };
    } // namespace

    AnimatedValue AnimatedValue::makeFromFloat4( const float4& value, const uint32 channelCount, const bool bUnset )
    {
        AnimatedValue result{};
        result._channelArray[0] = value._x;
        result._channelArray[1] = value._y;
        result._channelArray[2] = value._z;
        result._channelArray[3] = value._w;
        result._channelCount    = channelCount;
        result._bUnset          = bUnset;
        return result;
    }

    float4 AnimatedValue::toFloat4() const
    {
        return float4{ static_cast<float32>( _channelArray[0] ), static_cast<float32>( _channelArray[1] ), static_cast<float32>( _channelArray[2] ),
                       static_cast<float32>( _channelArray[3] ) };
    }

    uint32 AnimatedPropertyUtil::findInterpolatedCount( const ReflectBuiltinIndex builtinIndex )
    {
        const ReflectBuiltinTraits traits = ReflectBuiltinTraitTable::get( builtinIndex );
        // 쿼터니언은 성분 직선 보간이 회전 보간이 아니라 뺀다.
        if ( traits.hasRole( ReflectBuiltinRole::Interp ) == false || builtinIndex == ReflectBuiltinIndex::kquaternion )
            return 0;
        const ComponentOps* pOps = findComponentOps( traits._layout );
        return pOps != nullptr ? pOps->_pFindCount( builtinIndex ) : 0;
    }

    void AnimatedPropertyUtil::readComponents( const ReflectBuiltinIndex builtinIndex, const uint32 count, const void* pValue, float32* pOutComponents )
    {
        const ComponentOps* pOps = AnimatedValueInternal::findOps( builtinIndex );
        if ( pOps != nullptr )
            pOps->_pRead( builtinIndex, count, pValue, pOutComponents );
    }

    bool AnimatedPropertyUtil::writeComponents( const ReflectBuiltinIndex builtinIndex, const uint32 count, void* pValue, const float32* pComponents )
    {
        float32 currentArray[AnimatedValue::kMaxChannelCount]{};
        readComponents( builtinIndex, count, pValue, currentArray );
        bool bSame = true;
        for ( uint32 index = 0; index < count; ++index )
        {
            bSame = bSame && currentArray[index] == pComponents[index];
        }
        if ( bSame )
            return false;
        const ComponentOps* pOps = AnimatedValueInternal::findOps( builtinIndex );
        return pOps != nullptr && pOps->_pWrite( builtinIndex, count, pValue, pComponents );
    }

    bool AnimatedPropertyUtil::read( const TypeInfo& type, const void* pRoot, const string_view path, AnimatedValue& outValue )
    {
        AnimatedValueInternal::Leaf leaf{};
        return AnimatedValueInternal::tryGetLeaf( type, const_cast<void*>( pRoot ), path, leaf ) && AnimatedValueInternal::readLeaf( leaf, outValue );
    }

    bool AnimatedPropertyUtil::write( const TypeInfo& type, void* pRoot, const string_view path, const AnimatedValue& value, hashed_string& outRootName )
    {
        AnimatedValueInternal::Leaf leaf{};
        if ( AnimatedValueInternal::tryGetLeaf( type, pRoot, path, leaf ) == false || AnimatedValueInternal::writeLeaf( leaf, value ) == false )
            return false;
        outRootName = leaf._rootName;
        return true;
    }

    Component* AnimatedPropertyUtil::findComponent( const GameObject& object, const string_view componentPath, string_view& outPath )
    {
        const size_t dot = componentPath.find( '.' );
        if ( dot == string_view::npos )
            return nullptr;
        outPath = componentPath.substr( dot + 1 );
        return object.findComponentByTypeName( hashed_string( componentPath.substr( 0, dot ) ) );
    }
} // namespace sw
