#include "pch.h"

#include "Engine/Data/Serialization/Serializer/SecretText.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/SecureUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Process/Process.h"
#include "Core/Serialization/ReadLimits.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        void registerSecretRedactedTextHandler( SerializeContext& context, const utf8* pTypeName )
        {
            context.registerTextHandler(
                hashed_string( pTypeName ),
                []( const void* )
            { return string( kSecretRedactedText ); },
                []( void*, string_view )
            { return false; } ); // 글에는 값이 없다 — 가린 글을 값으로 읽지 않는다
        }

        struct SecretTextInternal
        {
            /** @brief 들어가는 구조체 깊이의 상한입니다. 컨테이너로 자기를 품는 형식에서 끝없이 돌지 않게 한다. */
            static constexpr ReadLimits kScanLimits = ReadLimits::depthOnly( 16 );

            [[nodiscard]] static bool hasSecret( const hashed_string& typeName, const SerializeContext& context, const uint32 depth )
            {
                if ( SecretTypeUtil::isSecretType( typeName ) )
                    return true;
                const TypeInfo* const pNested = depth < kScanLimits._maxDepth ? ValueSerializer::findNestedObjectType( typeName, nullptr, context ) : nullptr;
                if ( pNested == nullptr )
                    return false;
                return ContainerUtil::containsIf( pNested->getProperties(), [&context, depth]( const PropertyInfo& nestedProp )
                { return hasSecret( nestedProp, context, depth + 1 ); } );
            }

            [[nodiscard]] static bool hasSecret( const PropertyInfo& prop, const SerializeContext& context, const uint32 depth )
            {
                if ( prop._bIsContainer == SW_FALSE )
                    return hasSecret( prop._typeName, context, depth );
                return ContainerUtil::containsIf( prop._container.getLevels(), [&context, depth]( const NestedContainerInfo& level )
                { return hasSecret( level._elementTypeName, context, depth ) || hasSecret( level._keyTypeName, context, depth ); } );
            }
        };
    } // namespace

    bool SecretTypeUtil::isSecretType( const hashed_string& typeName )
    {
        static const hashed_string s_textName{ SecretText::kTypeName };
        static const hashed_string s_bytesName{ SecretBytes::kTypeName };
        static const hashed_string s_secret32Name{ Secret32::kTypeName };
        return typeName == s_textName || typeName == s_bytesName || typeName == s_secret32Name;
    }

    bool SecretTypeUtil::hasSecret( const PropertyInfo& prop, const SerializeContext& context )
    {
        return SecretTextInternal::hasSecret( prop, context, 0 );
    }

    void Secret32::registerSerializeHandler( SerializeContext& context )
    {
        registerSecretRedactedTextHandler( context, kTypeName );
    }

    void SecretText::registerSerializeHandler( SerializeContext& context )
    {
        registerSecretRedactedTextHandler( context, kTypeName );
    }

    void SecretBytes::registerSerializeHandler( SerializeContext& context )
    {
        registerSecretRedactedTextHandler( context, kTypeName );
    }

    SecretBytes::SecretBytes( const void* pData, size_t size )
        : _bytes( static_cast<const uint8*>( pData ), static_cast<const uint8*>( pData ) + size )
    {
    }

    SecretBytes::~SecretBytes()
    {
        secureZero();
    }

    SecretBytes::SecretBytes( SecretBytes&& other ) noexcept
        : _bytes{ std::move( other._bytes ) }
    {
        other._bytes.clear();
    }

    SecretBytes& SecretBytes::operator=( const SecretBytes& other )
    {
        if ( this != &other )
        {
            secureZero(); // 짧은 값으로 덮으면 앞 값의 꼬리가 버퍼에 남는다
            _bytes = other._bytes;
        }
        return *this;
    }

    SecretBytes& SecretBytes::operator=( SecretBytes&& other ) noexcept
    {
        if ( this != &other )
        {
            secureZero(); // 받는 쪽의 옛 블록은 옮겨 받으며 놓인다
            _bytes = std::move( other._bytes );
            other._bytes.clear();
        }
        return *this;
    }

    bool SecretBytes::isEqual( const SecretBytes& other ) const
    {
        return SecureUtil::equalsConstantTime( revealText(), other.revealText() );
    }

    void SecretBytes::secureZero()
    {
        if ( _bytes.empty() == false )
            Memory::secureZero( _bytes.data(), _bytes.size() );
        _bytes.clear();
    }

    Secret32::~Secret32()
    {
        secureZero();
    }

    bool Secret32::isEqual( const Secret32& other ) const
    {
        return SecureUtil::equalsConstantTime( _byteArray, other._byteArray, sizeof( _byteArray ) );
    }

    void Secret32::secureZero()
    {
        Memory::secureZero( _byteArray, sizeof( _byteArray ) );
    }

    SecretText::SecretText( string_view text )
        : _text{ text }
    {
    }

    // NOLINTNEXTLINE(modernize-pass-by-value): 값으로 받아 옮기면 인자의 작은 글 버퍼에 비밀이 남는다(헤더의 "옮기기는 두지 않는다" 와 같은 까닭)
    SecretText::SecretText( const string& text )
        : _text{ text }
    {
    }

    SecretText::SecretText( const utf8* pText )
        : _text{ pText }
    {
    }

    SecretText::~SecretText()
    {
        secureZero();
    }

    SecretText& SecretText::operator=( const SecretText& other )
    {
        if ( this != &other )
        {
            secureZero(); // 짧은 글로 덮으면 앞 글의 꼬리가 버퍼에 남는다
            _text = other._text;
        }
        return *this;
    }

    void SecretText::secureZero()
    {
        StringUtil::wipeSecret( _text );
    }

    bool SecretText::isEqual( string_view other ) const
    {
        return SecureUtil::equalsConstantTime( reveal(), other );
    }

    bool SecretText::tryReadEnvironment( string_view environmentName, SecretText& outSecret )
    {
        outSecret.secureZero();
        string     value;
        const bool bSet = environmentName.empty() == false && Process::tryReadEnvironment( environmentName, value );
        if ( bSet )
            outSecret = SecretText( value );
        StringUtil::wipeSecret( value );
        return bSet;
    }
} // namespace sw
