#include "pch.h"

#include "Core/String/TextCursor.h"

#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    bool TextCursor::consume( utf8 ch )
    {
        if ( isAtEnd() || _text[_position] != ch )
            return false;
        ++_position;
        return true;
    }

    bool TextCursor::consume( string_view literal )
    {
        if ( startsWith( literal ) == false )
            return false;
        _position += literal.size();
        return true;
    }

    bool TextCursor::consumeWord( string_view word )
    {
        if ( startsWith( word ) == false || CharUtil::isIdentifierChar( peek( word.size() ) ) )
            return false;
        _position += word.size();
        return true;
    }

    string_view TextCursor::readIdentifier()
    {
        if ( CharUtil::isIdentifierStart( peek() ) == false )
            return {};
        return readWhile( []( utf8 ch )
        { return CharUtil::isIdentifierChar( ch ); } );
    }

    bool TextCursor::readNumber( float64& outValue )
    {
        const auto isDigitAt = [this]( size_t index )
        { return index < _text.size() && CharUtil::isDigit( _text[index] ); };
        size_t end = _position;
        while ( isDigitAt( end ) )
        {
            ++end;
        }
        if ( end == _position )
            return false;
        const bool bDotFollows = end < _text.size() && _text[end] == '.';
        if ( bDotFollows && isDigitAt( end + 1 ) )
        {
            ++end;
            while ( isDigitAt( end ) )
            {
                ++end;
            }
        }
        if ( StringUtil::parseDouble( _text.substr( _position, end - _position ), outValue ) == false )
            return false;
        _position = end;
        return true;
    }

    void TextCursor::getLineAndColumn( uint32& outLine, uint32& outColumn ) const
    {
        StringUtil::getLineAndColumn( _text, _position, outLine, outColumn );
    }

    Error TextCursor::makeError( const utf8* pMessage ) const
    {
        uint32 line   = 0;
        uint32 column = 0;
        getLineAndColumn( line, column );
        StringBuilder<constant::buffer::kMax64> locationBuilder;
        locationBuilder.appendFormat( "line %#, column %#", line, column );
        return Error{ ErrorKind::InvalidArgument, pMessage, locationBuilder.view() };
    }

    string TextCursor::formatError( string_view reason ) const
    {
        uint32 line   = 0;
        uint32 column = 0;
        getLineAndColumn( line, column );
        StringBuilder<constant::buffer::kMax256> errorBuilder;
        errorBuilder.appendFormat( "%# (line %#, column %#)", reason, line, column );
        return string( errorBuilder.view() );
    }
} // namespace sw
