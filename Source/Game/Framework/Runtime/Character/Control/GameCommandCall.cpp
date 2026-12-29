#include "pch.h"

#include "Game/Framework/Runtime/Character/Control/GameCommandCall.h"

#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringUtil.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/FunctionInfo.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectionInvoke.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        /** @brief 글 하나(함수 이름 · 글 인자)를 읽습니다. 상한을 넘거나 모자라면 false 입니다. */
        [[nodiscard]] bool readCommandText( BitReader& reader, string& outText )
        {
            vector<uint8> textBytes;
            if ( reader.readBlob( textBytes, GameCommandCall::kMaxNameBytes ) == false )
                return false;
            outText.assign( StringUtil::viewBytes( textBytes ) );
            return true;
        }
    } // namespace

    bool GameCommandCall::writeText( BitWriter& writer, string_view text )
    {
        if ( text.size() > static_cast<size_t>( kMaxNameBytes ) )
        {
            SW_LOG_ERROR_ID( "GameCommand.TextTooLong", "명령 호출을 적지 않았습니다: 글 '%#' 이 %# 바이트를 넘습니다", string( text ).c_str(), kMaxNameBytes );
            return false;
        }
        writer.writeBlob( reinterpret_cast<const uint8*>( text.data() ), static_cast<int32>( text.size() ) );
        return true;
    }

    bool GameCommandCall::writeArgument( BitWriter& writer, int32 number )
    {
        writer.writeVarInt( static_cast<int64>( number ) );
        return true;
    }

    bool GameCommandCall::writeArgument( BitWriter& writer, float32 number )
    {
        writer.writeFloat( number );
        return true;
    }

    bool GameCommandCall::invokeFunction( BitReader& reader, const TypeInfo& type, void* pInstance, const hashed_string& resultTypeName, ReflectedValue& outResult )
    {
        string functionName;
        if ( readCommandText( reader, functionName ) == false )
        {
            SW_LOG_ERROR_ID( "GameCommand.CallBroken", "'%#' 의 명령 호출 바이트가 깨졌습니다(함수 이름) — 부르지 않습니다", type._name.c_str() );
            return false;
        }
        // 기록의 함수 이름은 바깥 글이라 이름 표에 새로 넣지 않는다 — 이미 있는 이름(함수 이름)만 찾는다.
        const hashed_string       name      = hashed_string::findInterned( functionName );
        const FunctionInfo* const pFunction = name.empty() ? nullptr : type.findMethod( name );
        const bool                bMember   = pFunction != nullptr && pFunction->_metadata->hasFlag( FunctionMetadataFlag::Static | FunctionMetadataFlag::Constructor ) == false;
        const bool                bMarked   = bMember && pFunction->_metadata->hasFlag( FunctionMetadataFlag::Command );
        const bool                bCommand  = bMarked && pFunction->_pReturnType != nullptr && pFunction->_pReturnType->_pGetTypeName() == resultTypeName;
        if ( bCommand == false )
        {
            SW_LOG_ERROR_ID( "GameCommand.CallUnknown", "'%#' 에 명령 함수 '%#' 이 없습니다 — 결과 형식이 '%#' 인 `FUNCTION( Command )` 만 명령입니다", type._name.c_str(), functionName.c_str(), resultTypeName.c_str() );
            return false;
        }
        vector<ReflectedValue> listArgument;
        listArgument.reserve( pFunction->_listParameter.size() );
        for ( const FunctionParameterInfo& parameter : pFunction->_listParameter )
        {
            const ReflectBuiltinIndex builtinIndex = parameter._pType != nullptr ? parameter._pType->_builtinIndex : ReflectBuiltinIndex::kNone;
            const bool                bText        = builtinIndex == ReflectBuiltinOf<string>::kIndex || builtinIndex == ReflectBuiltinOf<hashed_string>::kIndex;
            string                    text;
            if ( builtinIndex == ReflectBuiltinOf<int32>::kIndex )
            {
                listArgument.push_back( ReflectedValue::make( reader.readVarInt<int32>() ) );
            }
            else if ( builtinIndex == ReflectBuiltinOf<float32>::kIndex )
            {
                listArgument.push_back( ReflectedValue::make( reader.readFiniteFloat() ) );
            }
            else if ( bText && readCommandText( reader, text ) )
            {
                listArgument.push_back( ReflectedValue::makeText( text ) );
            }
            else
            {
                SW_LOG_ERROR_ID( "GameCommand.CallArgument", "명령 함수 %#::%# 의 인자 '%#' 을 읽지 못했습니다 — 명령 인자는 `int32` · `float32` · 글입니다", type._name.c_str(), pFunction->_name.c_str(),
                                 parameter._name.c_str() );
                return false;
            }
        }
        if ( reader.hasFailed() )
        {
            SW_LOG_ERROR_ID( "GameCommand.CallBroken", "'%#' 의 명령 호출 바이트가 깨졌습니다(%# 의 인자) — 부르지 않습니다", type._name.c_str(), pFunction->_name.c_str() );
            return false;
        }
        const ReflectCallResult called = ReflectionInvoke::call( *pFunction, pInstance, listArgument, &outResult );
        if ( called != ReflectCallResult::Ok )
            SW_LOG_ERROR_ID( "GameCommand.CallFailed", "명령 함수 %#::%# 을 부르지 못했습니다: %#", type._name.c_str(), pFunction->_name.c_str(), EnumNameCache::getEnumName( called ) );
        return called == ReflectCallResult::Ok;
    }
} // namespace sw
