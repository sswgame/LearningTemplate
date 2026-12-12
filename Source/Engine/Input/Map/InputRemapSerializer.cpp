#include "pch.h"

#include "Engine/Input/Map/InputRemapSerializer.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Input/Map/InputMap.h"
#include "Engine/Input/RawInputEvent.h"
#include "Engine/Serialization/XML/XMLDocument.h"

#include "Foundation/Reflection/ReflectionValidation.h"

/**
 * @file InputRemapSerializer.cpp
 * @brief 플레이어 키 리매핑 파일(`<UserBindings>`)의 쓰기 · 읽기와 수정 키 이름 표를 구현합니다.
 * @details 파일은 `<action name>` 아래 바인딩 원소들이고, 맵 정의와 같은 원소 · 같은 스키마다(`InputMapXML`). 바인딩마다 레이어와 트리거를 적는다.
 */

namespace sw
{
    namespace
    {
        struct InputRemapSerializerInternal
        {
            struct ModifierNameEntry
            {
                const utf8* _pName;
                uint8       _bit;
            };
            /** @brief `<bind modifier="Ctrl+Shift">` 의 이름과 수정 키 비트입니다. 읽기와 쓰기가 이 표 하나를 쓴다. */
            static constexpr ModifierNameEntry kArrModifierNames[] = {
                { "Ctrl",  ModifierKey::Ctrl},
                {"Shift", ModifierKey::Shift},
                {  "Alt",   ModifierKey::Alt},
                {"Super", ModifierKey::Super},
            };
            static constexpr const utf8* kRootElement    = "UserBindings";
            static constexpr const utf8* kArrRootChild[] = { "action" };
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool InputRemapSerializer::save( const InputMap& map, const AbsolutePath& filePath )
    {
        if ( filePath.empty() )
            return false;

        XMLDocument   doc;
        const XMLNode root          = doc.appendRoot( InputRemapSerializerInternal::kRootElement );
        bool          bAllWritten   = true;
        uint32        remappedCount = 0;
        for ( const hashed_string& actionName : map.getActionNames() )
        {
            if ( map.isActionRemapped( actionName ) == false )
                continue;
            ++remappedCount;
            bAllWritten = InputMapXML::writeAction( root, map, actionName ) && bAllWritten;
        }
        // 바꾼 것이 없으면 파일을 남기지 않는다. 빈 파일이 남으면 다음 기동이 읽을 것도 없는 파일을 연다.
        if ( remappedCount == 0 )
            return FileUtil::exists( filePath ) == false || FileUtil::removeFile( filePath ).has_value();
        return bAllWritten && doc.saveCompleteToFile( filePath );
    }

    bool InputRemapSerializer::load( InputMap& map, const AbsolutePath& filePath )
    {
        // 재배치하지 않은 플레이어는 파일이 없다. 그것은 실패가 아니다.
        if ( filePath.empty() || FileUtil::exists( filePath ) == false )
            return true;

        // 사용자 바인딩은 `save` 가 디스크에 쓴 플레이어 파일이다. 에셋 id 가 아니므로 디스크 입구로 읽는다.
        XMLDocument doc;
        if ( doc.loadFromFile( filePath ) == false )
        {
            SW_LOG_WARNING_ID( "InputRemapSerializer.UserBindingsUnreadable", "사용자 바인딩 '%#' 을 읽지 못했다 - 기본 바인딩으로 둔다", filePath.str() );
            return false;
        }
        const XMLNode root = doc.getRoot( InputRemapSerializerInternal::kRootElement );
        if ( root.isValid() == false )
        {
            SW_LOG_WARNING_ID( "InputRemapSerializer.UserBindingsNoRoot", "사용자 바인딩 '%#' 에 <%#> 뿌리가 없다 - 기본 바인딩으로 둔다", filePath.str(), InputRemapSerializerInternal::kRootElement );
            return false;
        }

        // 따로 둔 맵에 읽고, 파일 전체가 맞을 때만 대상 맵에 옮긴다. 깨진 파일이 키 몇 개만 바꾼 맵을 남기지 않는다.
        ValidationContext context( filePath.str() );
        bool              bValid = root.reportUnknownChildren( InputRemapSerializerInternal::kArrRootChild, context );
        InputMap          read;
        for ( XMLNode actionNode = root.findChild( "action" ); actionNode.isValid(); actionNode = actionNode.findNextSibling( "action" ) )
        {
            InputMapXML::readAction( read, actionNode, hashed_string{}, context, bValid ); // `save` 가 바인딩마다 레이어를 적는다
        }
        if ( bValid == false )
            context.addError( "InputRemapSerializer.UserBindingsInvalidAttribute", "the user bindings have invalid attribute values (listed above)" );
        (void)context.report();
        if ( bValid == false )
            return false;
        // 낡은 액션(에셋에서 지웠거나 바인딩 수 · 레이어가 바뀐 것)은 그 액션만 기본으로 둔다. 나머지 재배치까지 버리면 에셋을 고칠 때마다 플레이어 설정이 사라진다.
        (void)map.applyUserBindings( read, filePath.str() );
        return true;
    }

    bool InputRemapSerializer::tryParseModifierNames( string_view text, uint8& outModifierMask )
    {
        outModifierMask = ModifierKey::None;
        while ( true )
        {
            const size_t      plusIndex = text.find( '+' );
            const string_view token     = text.substr( 0, plusIndex );
            uint8             bit       = ModifierKey::None;
            for ( const InputRemapSerializerInternal::ModifierNameEntry& entry : InputRemapSerializerInternal::kArrModifierNames )
            {
                if ( StringUtil::equals( token, entry._pName, TextCase::IgnoreCase ) )
                    bit = entry._bit;
            }
            if ( bit == ModifierKey::None || ( outModifierMask & bit ) != 0 )
                return false;
            outModifierMask = static_cast<uint8>( outModifierMask | bit );
            if ( plusIndex == string_view::npos )
                return true;
            text = text.substr( plusIndex + 1 );
        }
    }

    string InputRemapSerializer::formatModifierNames( uint8 modifierMask )
    {
        string text;
        for ( const InputRemapSerializerInternal::ModifierNameEntry& entry : InputRemapSerializerInternal::kArrModifierNames )
        {
            if ( ( modifierMask & entry._bit ) == 0 )
                continue;
            if ( text.empty() == false )
                text += "+";
            text += entry._pName;
        }
        return text;
    }
} // namespace sw
