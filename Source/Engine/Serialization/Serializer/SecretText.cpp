#include "pch.h"

#include "Engine/Serialization/Serializer/SecretText.h"

#include "Core/Hash/SecureUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Process/Process.h"
#include "Core/String/StringUtil.h"

#include "Engine/Serialization/Serializer/SerializeContext.h"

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
    } // namespace

    void Secret32::registerSerializeHandler( SerializeContext& context )
    {
        registerSecretRedactedTextHandler( context, "Secret32" );
    }

    void SecretText::registerSerializeHandler( SerializeContext& context )
    {
        registerSecretRedactedTextHandler( context, "SecretText" );
    }

    void SecretBytes::registerSerializeHandler( SerializeContext& context )
    {
        registerSecretRedactedTextHandler( context, "SecretBytes" );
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
        return SecureUtil::equalsConstantTime( _arrByte, other._arrByte, sizeof( _arrByte ) );
    }

    void Secret32::secureZero()
    {
        Memory::secureZero( _arrByte, sizeof( _arrByte ) );
    }

    SecretText::SecretText( string_view text )
        : _text{ text }
    {
    }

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
