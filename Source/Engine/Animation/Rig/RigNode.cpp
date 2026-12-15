#include "pch.h"

#include "Engine/Animation/Rig/RigNode.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Engine/Animation/Rig/RigIKSolver.h"
#include "Engine/Animation/Rig/RigInstance.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Serialization/XML/XMLFields.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        /** @brief "key '<키>' <설명>" 형태의 오류 문장입니다. */
        string makeKeyMessage( string_view key, string_view what )
        {
            StringBuilder<constant::buffer::kMax256> builder;
            builder.appendFormat( "key '%#' %#", key, what );
            return string( builder.view() );
        }

        /** @brief 목록 원소 요소의 이름입니다. */
        constexpr string_view kItemTag = "item";
    } // namespace

    size_t RigXMLList::size() const
    {
        size_t count{ 0 };
        for ( XMLNode item = _listNode.findChild(); item.isValid(); item = item.findNextSibling() )
        {
            ++count;
        }
        return count;
    }

    XMLNode RigXMLList::at( size_t index ) const
    {
        XMLNode item = _listNode.findChild();
        for ( size_t skipped = 0; item.isValid() && skipped < index; ++skipped )
        {
            item = item.findNextSibling();
        }
        return item;
    }

    RigXMLReader::RigXMLReader( const XMLNode& element, ValidationContext& issues )
        : _element{ element }
        , _listUsedKey{}
        , _issues{ issues }
        , _bOk{ SW_TRUE }
    {
        if ( _element.isValid() == false )
            fail( "expected an element" );
    }

    void RigXMLReader::fail( string_view message )
    {
        _issues.addError( "Rig.Rig", "%#", message );
        _bOk = SW_FALSE;
    }

    template <typename T>
    bool RigXMLReader::readAttribute( string_view key, Requirement requirement, T& inoutValue )
    {
        _listUsedKey.push_back( string{ key } );
        if ( _element.isValid() == false )
            return false; // 생성자가 이미 실패로 두었다
        const string      keyText{ key };
        ValidationContext issues;
        const bool        bRead = XMLReadUtil::readAttribute( _element, keyText.c_str(), requirement, issues, inoutValue );
        for ( const ValidationIssue& issue : issues.getIssues() )
        {
            fail( issue._message );
        }
        return bRead;
    }

    template SW_API bool RigXMLReader::readAttribute<int32>( string_view, Requirement, int32& );
    template SW_API bool RigXMLReader::readAttribute<uint32>( string_view, Requirement, uint32& );
    template SW_API bool RigXMLReader::readAttribute<float32>( string_view, Requirement, float32& );
    template SW_API bool RigXMLReader::readAttribute<bool>( string_view, Requirement, bool& );
    template SW_API bool RigXMLReader::readAttribute<float3>( string_view, Requirement, float3& );
    template SW_API bool RigXMLReader::readAttribute<quaternion>( string_view, Requirement, quaternion& );
    template SW_API bool RigXMLReader::readAttribute<hashed_string>( string_view, Requirement, hashed_string& );

    XMLNode RigXMLReader::readChild( string_view key, Requirement requirement )
    {
        _listUsedKey.push_back( string{ key } );
        if ( _element.isValid() == false )
            return XMLNode{};
        const string  keyText{ key };
        const XMLNode child = _element.findChild( keyText.c_str() );
        if ( child.isValid() == false && requirement == Requirement::Required )
        {
            fixed_string<constant::buffer::kMax256> message;
            message.assignFormatTruncated( "missing required key '%#'", key );
            fail( message );
        }
        return child;
    }

    bool RigXMLReader::readNameList( string_view key, Requirement requirement, vector<hashed_string>& outListValue )
    {
        const XMLNode listNode = readChild( key, requirement );
        if ( listNode.isValid() == false )
            return requirement == Requirement::Optional;
        if ( listNode.findChild().isValid() == false )
        {
            fail( makeKeyMessage( key, "must be a non-empty list of names" ) );
            return false;
        }
        vector<hashed_string> listValue;
        for ( XMLNode element = listNode.findChild(); element.isValid(); element = element.findNextSibling() )
        {
            const hashed_string name( StringUtil::trim( string_view{ element.getText() } ) );
            // 빈 글과 빈 이름의 철자(`none`)를 함께 막는다 — 속성 이름(`XMLReadUtil::readAttribute<hashed_string>`)과 같은 규칙이다.
            if ( hashed_string::matchesWrittenName( element.getName(), kItemTag ) == false || name.empty() )
            {
                fail( makeKeyMessage( key, "must hold only <item> names that are not empty or 'none'" ) );
                return false;
            }
            listValue.push_back( name );
        }
        outListValue = std::move( listValue );
        return true;
    }

    RigXMLList RigXMLReader::readArray( string_view key, Requirement requirement )
    {
        const XMLNode listNode = readChild( key, requirement );
        for ( XMLNode element = listNode.findChild(); element.isValid(); element = element.findNextSibling() )
        {
            if ( hashed_string::matchesWrittenName( element.getName(), kItemTag ) == false )
            {
                fail( makeKeyMessage( key, "must hold only <item> elements" ) );
                return RigXMLList{};
            }
        }
        return RigXMLList{ listNode };
    }

    XMLNode RigXMLReader::readObject( string_view key, Requirement requirement )
    {
        return readChild( key, requirement );
    }

    bool RigXMLReader::readProperties( void* pInstance, const void* pDefaults, const TypeInfo& typeInfo )
    {
        for ( const PropertyInfo& prop : typeInfo.getPropertiesWithBase() )
        {
            _listUsedKey.push_back( XMLFields::getAttributeName( prop ) );
        }
        if ( _element.isValid() == false )
            return false;
        // 모르는 키는 `finish` 가 손으로 읽은 키(이름 목록 등)와 함께 낸다 — 칸 읽기는 그 밖의 오류만 이 리더의 오류로 옮긴다.
        ValidationContext fieldIssues;
        // 판정은 리더 상태로 한다 — `XMLFields::readProperties` 의 반환은 모르는 키에도 거짓이지만, 모르는 키는 아직 다른 칸 읽기가 맡을 수 있다.
        (void)XMLFields::readProperties( _element, pInstance, pDefaults, typeInfo, fieldIssues );
        for ( const ValidationIssue& issue : fieldIssues.getIssues() )
        {
            if ( StringUtil::equals( issue._pLogID, "XMLFields.UnknownField" ) == false )
                fail( issue._message );
        }
        return isOk();
    }

    bool RigXMLReader::finish()
    {
        if ( _element.isValid() )
        {
            const auto isUsedKey = [this]( const utf8* pWritten )
            { return VectorUtil::containsIf( _listUsedKey, [pWritten]( const string& used )
              { return hashed_string::matchesWrittenName( pWritten, used ); } ); };
            for ( XMLAttribute attribute = _element.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
            {
                if ( isUsedKey( attribute.getName() ) == false )
                {
                    fixed_string<constant::buffer::kMax256> message;
                    message.assignFormatTruncated( "unknown key '%#'", attribute.getName() );
                    fail( message );
                }
            }
            for ( XMLNode child = _element.findChild(); child.isValid(); child = child.findNextSibling() )
            {
                if ( isUsedKey( child.getName() ) == false )
                {
                    fixed_string<constant::buffer::kMax256> message;
                    message.assignFormatTruncated( "unknown key '%#'", child.getName() );
                    fail( message );
                }
            }
        }
        return isOk();
    }

    bool RigBindContext::findBone( const hashed_string& name, uint32& outBone ) const
    {
        const optional<uint32> boneIndex = ( _pSkeleton != nullptr ) ? _pSkeleton->findBoneIndex( name ) : optional<uint32>{};
        if ( boneIndex.has_value() == false )
        {
            SW_LOG_ERROR_ID( "Rig.RigUnknownBone", "Rig '%#': unknown bone '%#'", _label, name.c_str() );
            return false;
        }
        outBone = *boneIndex;
        return true;
    }

    bool RigBindContext::findTarget( const hashed_string& name, uint32& outTarget ) const
    {
        const optional<uint32> targetIndex = ( _pInstance != nullptr ) ? _pInstance->findTargetIndex( name ) : optional<uint32>{};
        if ( targetIndex.has_value() == false )
        {
            SW_LOG_ERROR_ID( "Rig.RigUnknownTarget", "Rig '%#': unknown target '%#'", _label, name.c_str() );
            return false;
        }
        outTarget = *targetIndex;
        return true;
    }

    bool RigBindContext::findBones( const vector<hashed_string>& listName, vector<uint32>& outListBone, bool bChain ) const
    {
        outListBone.clear();
        for ( const hashed_string& name : listName )
        {
            uint32 bone = 0;
            if ( findBone( name, bone ) == false )
                return false;
            outListBone.push_back( bone );
        }
        if ( bChain == false )
            return true;
        for ( size_t index = 1; index < outListBone.size(); ++index )
        {
            // 사슬은 각 본이 다음 본의 조상이어야 한다(사이에 본이 끼어도 된다. 예를 들어 팔뚝, 손목, 손 순서다).
            int32 current = static_cast<int32>( outListBone[index] );
            while ( current >= 0 && current != static_cast<int32>( outListBone[index - 1] ) )
            {
                current = _pSkeleton->getBone( static_cast<uint32>( current ) )._parentIndex;
            }
            if ( current < 0 )
            {
                SW_LOG_ERROR_ID( "Rig.RigChainBoneNot", "Rig '%#': chain bone '%#' is not a descendant of '%#'", _label, listName[index].c_str(), listName[index - 1].c_str() );
                return false;
            }
        }
        return true;
    }

    optional<RigOutputPinRef> RigOutputPin::find( span<const RigOutputPin> listPin, string_view output )
    {
        for ( uint32 pinIndex = 0; pinIndex < listPin.size(); ++pinIndex )
        {
            const RigOutputPin& pin = listPin[pinIndex];
            if ( pin._bIndexed == false )
            {
                if ( output == pin._name )
                    return RigOutputPinRef{ pinIndex, 0 };
                continue;
            }
            // `<이름>_<번호>` — 꼬리 전체를 수로 읽는다(한 글자만 보면 열째 발부터 틀린 원소를 가리킨다).
            const bool bPrefixed = output.size() > pin._name.size() + 1 && output.substr( 0, pin._name.size() ) == pin._name && output[pin._name.size()] == '_';
            if ( bPrefixed == false )
                continue;
            int32 element = 0;
            if ( StringUtil::parseInt( output.substr( pin._name.size() + 1 ), element ) && element >= 0 )
                return RigOutputPinRef{ pinIndex, static_cast<uint32>( element ) };
        }
        return nullopt;
    }

    RigNode::RigNode()
        : _common{}
        , _typeName{}
    {
    }

    bool RigNode::setControl( const hashed_string& control, float32 value )
    {
        // 조절 값은 게임 코드 · 시나리오가 넣는다. NaN 은 범위 비교를 모두 통과해 정수 변환(UB)이나 풀이로 들어가 포즈를 NaN 으로 만든다.
        if ( MathUtil::isFinite( value ) == false )
            return false;
        return applyControl( control, value );
    }

    bool RigNode::getOutputValue( const hashed_string& output, float32& outValue ) const
    {
        const optional<RigOutputPinRef> ref = RigOutputPin::find( getOutputPins(), output.view() );
        return ref.has_value() && readOutput( *ref, outValue );
    }

    bool RigNode::parseCommon( RigXMLReader& reader )
    {
        auto [common, bOk] = reader.readProperties<RigNodeCommonParams>(); // 키 · 기본값 · 범위(가중치 0..1, 화면 크기 >= 0)는 RigNodeCommonParams 의 PROPERTY
        _common            = common;
        return bOk;
    }
} // namespace sw
