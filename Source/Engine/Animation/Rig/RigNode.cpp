#include "pch.h"

#include "Engine/Animation/Rig/RigNode.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"

#include "Engine/Animation/Rig/RigInstance.h"
#include "Engine/Animation/Skeletal/Skeleton.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    bool RigBindContext::tryGetBone( const hashed_string& name, uint32& outBone ) const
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

    bool RigBindContext::tryGetTarget( const hashed_string& name, uint32& outTarget ) const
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

    bool RigBindContext::tryGetBones( const vector<hashed_string>& listName, vector<uint32>& outListBone, bool bChain ) const
    {
        outListBone.clear();
        for ( const hashed_string& name : listName )
        {
            uint32 bone = 0;
            if ( tryGetBone( name, bone ) == false )
                return false;
            outListBone.push_back( bone );
        }
        if ( bChain == false )
            return true;
        for ( size_t index = 1; index < outListBone.size(); ++index )
        {
            // 사슬은 각 본이 다음 본의 조상이어야 한다(사이에 본이 끼어도 된다. 예를 들어 팔뚝, 손목, 손 순서다).
            if ( _pSkeleton->hasAncestor( outListBone[index], outListBone[index - 1] ) == false )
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

    bool RigNode::tryGetOutputValue( const hashed_string& output, float32& outValue ) const
    {
        const optional<RigOutputPinRef> ref = RigOutputPin::find( getOutputPins(), output.view() );
        return ref.has_value() && readOutput( *ref, outValue );
    }

    bool RigNode::failParse( ValidationContext& issues, string_view message )
    {
        issues.addError( "Rig.Rig", "%#", message );
        return false;
    }

    unique_ptr<RigNode> RigNodeEntry::createNode() const
    {
        unique_ptr<RigNode> node = _factory();
        if ( node != nullptr )
            node->_typeName = hashed_string( _name ); // 데이터의 철자가 아니라 등록 이름이다 — 이름 찾기는 대소문자를 무시해 "jiggle" 로 적은 노드가 종류 비교(`kTypeName`)에서 빠졌다
        return node;
    }

    SW_DEFINE_LOCKED_REGISTRATION_LIST( RigNodeEntry::getEntries, const RigNodeEntry, "RigNodeRegistry", RegistrationOrder::ByOrderThenName, TextCase::IgnoreCase )
} // namespace sw
