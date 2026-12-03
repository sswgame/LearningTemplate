#include "pch.h"

#include "Engine/Animation/Notify/AnimationNotifyTable.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Foundation/StagedRead.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Engine/Asset/Cache/SharedAssetCacheSubsystem.h"
#include "Engine/Character/CharacterDataReader.h"
#include "Engine/Foundation/EngineSubsystemRegistration.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

namespace sw
{
    namespace
    {
        struct AnimationNotifyTableInternal
        {
            /** @brief 공유 캐시의 로더 — 엔진 기본 처리기 레지스트리로 읽습니다. */
            [[nodiscard]] static bool loadNotifyTable( const AssetID& assetID, AnimationNotifyTable& outTable ) { return outTable.loadFromAsset( assetID, sw::engine::getSubsystem<AnimationNotifyHandlerRegistrySubsystem>() ); }

            /** @brief 처리기 인자 선언에서 이름의 것을 찾습니다. */
            static const AnimationNotifyParamDesc* findParamDef( vector_reference<const AnimationNotifyParamDesc> listDef, const utf8* pName )
            {
                for ( const AnimationNotifyParamDesc& def : listDef )
                {
                    if ( StringUtil::equals( def._pName, pName ) )
                        return &def;
                }
                return nullptr;
            }

            /** @brief 적지 않은 선택 인자 하나를 선언의 "적지 않음" 값으로 만듭니다. */
            static AnimationNotifyParam makeAbsentParam( const AnimationNotifyParamDesc& def )
            {
                AnimationNotifyParam param;
                param._name   = hashed_string( def._pName );
                param._kind   = def._kind;
                param._number = def._absentNumber;
                param._bValue = def._bAbsentBool;
                return param;
            }

            /** @brief 인자 하나를 선언된 종류로 읽습니다. 값이 틀리면 리더에 오류가 쌓이고 로드가 실패합니다. */
            static AnimationNotifyParam readParam( const XMLNode& node, const AnimationNotifyParamDesc& def, CharacterDataReader& reader )
            {
                AnimationNotifyParam param;
                param._name = hashed_string( def._pName );
                param._kind = def._kind;
                switch ( def._kind )
                {
                    case AnimationNotifyParamKind::Name:
                    {
                        reader.readAttribute( node, def._pName, Requirement::Required, param._nameValue );
                        break;
                    }
                    case AnimationNotifyParamKind::Text:
                    {
                        param._text = string( node.getAttributeText( def._pName ) );
                        if ( param._text.empty() )
                        {
                            fixed_string<constant::buffer::kMax256> message;
                            formatstring( message.data(), message.capacity(), "has an empty '%#'", def._pName );
                            reader.addError( "Character.NotifyValueEmpty", node, message );
                        }
                        break;
                    }
                    case AnimationNotifyParamKind::Float:
                    {
                        reader.readAttribute( node, def._pName, Requirement::Required, param._number );
                        break;
                    }
                    case AnimationNotifyParamKind::Vector:
                    {
                        reader.readAttribute( node, def._pName, Requirement::Required, param._vector );
                        break;
                    }
                    case AnimationNotifyParamKind::Bool:
                    {
                        reader.readAttribute( node, def._pName, Requirement::Required, param._bValue );
                        break;
                    }
                }
                return param;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    const AnimationNotifyParam* AnimationNotifyEntry::findParam( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&AnimationNotifyParam::_name>( _listParam, name );
    }

    const AnimationNotifyParam* AnimationNotifyEntry::findDeclaredParam( const hashed_string& name ) const
    {
        const AnimationNotifyParam* pParam = findParam( name );
        SW_LOG_ASSERT( pParam != nullptr, "Handler '%#' asked for argument '%#' it does not declare", _handlerName.c_str(), name.c_str() );
        return pParam;
    }

    hashed_string AnimationNotifyEntry::getNameParam( const hashed_string& name ) const
    {
        const AnimationNotifyParam* pParam = findDeclaredParam( name );
        return pParam != nullptr ? pParam->_nameValue : hashed_string{};
    }

    string AnimationNotifyEntry::getTextParam( const hashed_string& name ) const
    {
        const AnimationNotifyParam* pParam = findDeclaredParam( name );
        return pParam != nullptr ? pParam->_text : string{};
    }

    float32 AnimationNotifyEntry::getFloatParam( const hashed_string& name ) const
    {
        const AnimationNotifyParam* pParam = findDeclaredParam( name );
        return pParam != nullptr ? pParam->_number : 0.0f;
    }

    float3 AnimationNotifyEntry::getVectorParam( const hashed_string& name ) const
    {
        const AnimationNotifyParam* pParam = findDeclaredParam( name );
        return pParam != nullptr ? pParam->_vector : float3{};
    }

    bool AnimationNotifyEntry::getBoolParam( const hashed_string& name ) const
    {
        const AnimationNotifyParam* pParam = findDeclaredParam( name );
        return pParam != nullptr && pParam->_bValue;
    }
} // namespace sw

namespace sw
{
    bool AnimationNotifyTable::loadFromDetachedText( string_view xmlText, string_view sourceName, const AnimationNotifyHandlerRegistrySubsystem& registry )
    {
        CharacterDataReader reader( sourceName );
        XMLDocument         document;
        XMLNode             root;
        const bool          bRoot = reader.parseRoot( document, xmlText, "AnimationNotifies", root );
        return StagedRead::into( *this, [&]( AnimationNotifyTable& staged )
        {
            if ( bRoot )
                staged.readRoot( root, registry, reader );
            return reader.finish();
        } );
    }

    bool AnimationNotifyTable::loadFromAsset( const AssetID& assetID, const AnimationNotifyHandlerRegistrySubsystem& registry )
    {
        CharacterDataReader reader( assetID.view() );
        XMLDocument         document;
        XMLNode             root;
        const bool          bRoot = reader.loadRoot( document, assetID, "AnimationNotifies", root );
        return StagedRead::into( *this, [&]( AnimationNotifyTable& staged )
        {
            if ( bRoot )
                staged.readRoot( root, registry, reader );
            return reader.finish();
        } );
    }

    const AnimationNotifyEntry* AnimationNotifyTable::findEntry( const hashed_string& notify ) const
    {
        return VectorUtil::findBy<&AnimationNotifyEntry::_notify>( _listEntry, notify );
    }

    void AnimationNotifyTable::readRoot( const XMLNode& root, const AnimationNotifyHandlerRegistrySubsystem& registry, CharacterDataReader& reader )
    {
        reader.reportUnexpectedAttributes( root );
        for ( XMLNode child = root.findChild(); child; child = child.findNextSibling() )
        {
            if ( child.isNamed( "Notify" ) )
                readEntry( child, registry, reader );
            else if ( child.isNamed( "FootContact" ) )
                readFootContact( child, reader );
            else
                reader.reportUnknownElement( child );
        }
        // 발 닿음은 테이블의 알림을 낸다 — 줄 순서와 상관없이 다 읽은 뒤에 이름을 맞춘다.
        for ( const AnimationFootContactDef& def : _listFootContact )
        {
            if ( findEntry( def._notify ) == nullptr )
            {
                fixed_string<constant::buffer::kMax256> message;
                formatstring( message.data(), message.capacity(), "FootContact names notify '%#' that has no <Notify> entry", def._notify.c_str() );
                reader.addError( "Character.FootContactNotifyMissing", message );
            }
        }
    }

    bool AnimationNotifyTable::isFootContactNotify( const hashed_string& notify ) const
    {
        return VectorUtil::containsBy<&AnimationFootContactDef::_notify>( _listFootContact, notify );
    }

    void AnimationNotifyTable::readFootContact( const XMLNode& node, CharacterDataReader& reader )
    {
        auto [def, bDefRead] = reader.readProperties<AnimationFootContactDef>( node );
        if ( bDefRead == false ) // 칸 · 양수 속도는 AnimationFootContactDef 의 PROPERTY 가 본다
            return;
        if ( def._releaseHeight <= def._contactHeight )
            reader.addError( "Character.FootContactHeightOrder", node, "needs 'release_height' above 'contact_height'" );
        if ( isFootContactNotify( def._notify ) )
        {
            fixed_string<constant::buffer::kMax256> message;
            formatstring( message.data(), message.capacity(), "repeats foot contact notify '%#'", def._notify.c_str() );
            reader.addError( "Character.FootContactRepeated", node, message );
            return;
        }
        _listFootContact.push_back( def );
    }

    void AnimationNotifyTable::readEntry( const XMLNode& node, const AnimationNotifyHandlerRegistrySubsystem& registry, CharacterDataReader& reader )
    {
        AnimationNotifyEntry entry;
        reader.readAttribute( node, "name", Requirement::Required, entry._notify );
        reader.readAttribute( node, "handler", Requirement::Required, entry._handlerName );
        if ( entry._notify.empty() || entry._handlerName.empty() )
            return;
        entry._pHandler = registry.findHandler( entry._handlerName );
        if ( entry._pHandler == nullptr )
        {
            fixed_string<constant::buffer::kMax256> message;
            formatstring( message.data(), message.capacity(), "names unknown handler '%#'", entry._handlerName.c_str() );
            reader.addError( "Character.NotifyHandlerUnknown", node, message );
            return;
        }
        const vector_reference<const AnimationNotifyParamDesc> listDef = entry._pHandler->getParams();
        // 테이블 항목은 처리기가 선언한 인자만 쓸 수 있다. 모르는 필드는 오타이므로 오류다.
        for ( XMLAttribute attribute = node.getFirstAttribute(); attribute; attribute = attribute.getNext() )
        {
            const utf8* pName      = attribute.getName();
            const bool  bBaseField = XMLNode::isSameName( pName, "name" ) || XMLNode::isSameName( pName, "handler" );
            if ( bBaseField == false && AnimationNotifyTableInternal::findParamDef( listDef, pName ) == nullptr )
            {
                fixed_string<constant::buffer::kMax512> message;
                formatstring( message.data(), message.capacity(), "has unknown argument '%#' for handler '%#'", pName, entry._handlerName.c_str() );
                reader.addError( "Character.NotifyArgumentUnknown", node, message );
            }
        }
        // 선언한 인자는 모두 채운다 — 적지 않은 선택 인자는 선언의 "적지 않음" 값이고, 처리기는 대신할 값을 따로 들지 않는다.
        for ( const AnimationNotifyParamDesc& def : listDef )
        {
            if ( node.hasAttribute( def._pName ) )
            {
                entry._listParam.push_back( AnimationNotifyTableInternal::readParam( node, def, reader ) );
            }
            else if ( def._bRequired )
            {
                fixed_string<constant::buffer::kMax512> message;
                formatstring( message.data(), message.capacity(), "needs argument '%#' for handler '%#'", def._pName, entry._handlerName.c_str() );
                reader.addError( "Character.NotifyArgumentMissing", node, message );
            }
            else
            {
                entry._listParam.push_back( AnimationNotifyTableInternal::makeAbsentParam( def ) );
            }
        }
        if ( findEntry( entry._notify ) != nullptr )
        {
            fixed_string<constant::buffer::kMax256> message;
            formatstring( message.data(), message.capacity(), "repeats notify '%#'", entry._notify.c_str() );
            reader.addError( "Character.NotifyRepeated", node, message );
            return;
        }
        _listEntry.push_back( std::move( entry ) );
    }
} // namespace sw

namespace sw
{
    AnimationNotifyHandlerRegistrySubsystem::AnimationNotifyHandlerRegistrySubsystem()
        : _registry{}
    {
        (void)AnimationNotifyHandlerRegistrySubsystem::registerBuiltInHandlers( *this ); // 빈 표의 내장 이름이다 — 겹치면 레지스트리가 오류로 알린다
    }

    AnimationNotifyHandlerRegistrySubsystem::~AnimationNotifyHandlerRegistrySubsystem() = default;

    SW_ENGINE_SUBSYSTEM_WITH_SLOT( AnimationNotifyHandlerRegistrySubsystem, GameVisible, Process, Shared, (), SW_ENGINE_DEFAULT_FACTORY( AnimationNotifyHandlerRegistrySubsystem ) );

    bool AnimationNotifyHandlerRegistrySubsystem::registerHandler( const hashed_string& name, unique_ptr<IAnimationNotifyHandler> handler )
    {
        SW_ASSERT( handler != nullptr );
        return _registry.addLogged( name, std::move( handler ), "Animation notify handler" );
    }

    const IAnimationNotifyHandler* AnimationNotifyHandlerRegistrySubsystem::findHandler( const hashed_string& name ) const
    {
        const unique_ptr<IAnimationNotifyHandler>* pHandler = _registry.find( name );
        return pHandler == nullptr ? nullptr : pHandler->get();
    }
} // namespace sw

namespace sw
{
    SW_SHARED_ASSET_CACHE( AnimationNotifyTable, AnimationNotifyTable,
                           AnimationNotifyTable::kAssetType.withLoader( AssetTypeLoader::with<AnimationNotifyTable, &AnimationNotifyTableInternal::loadNotifyTable>( MemoryTag::Animation ) ) );
} // namespace sw

namespace sw
{
    AnimationFootContactTracker::AnimationFootContactTracker()
        : _previousHeight{ 0.0f }
        , _bHasPrevious{ SW_FALSE }
        , _bPlanted{ SW_FALSE }
        , _bMissingBoneReported{ SW_FALSE }
    {
    }

    bool AnimationFootContactTracker::update( const AnimationFootContactDef& def, float32 footHeight, float32 deltaSeconds )
    {
        if ( deltaSeconds <= 0.0f )
            return false;
        if ( _bHasPrevious == SW_FALSE )
        {
            _previousHeight = footHeight;
            _bHasPrevious   = SW_TRUE;
            _bPlanted       = footHeight <= def._contactHeight ? SW_TRUE : SW_FALSE;
            return false;
        }
        const float32 verticalSpeed = MathUtil::abs( footHeight - _previousHeight ) / deltaSeconds;
        _previousHeight             = footHeight;
        if ( _bPlanted == SW_TRUE )
        {
            if ( footHeight > def._releaseHeight )
                _bPlanted = SW_FALSE;
            return false;
        }
        const bool bTouched = footHeight <= def._contactHeight && verticalSpeed <= def._maxVerticalSpeed;
        if ( bTouched )
            _bPlanted = SW_TRUE;
        return bTouched;
    }

    void AnimationFootContactTracker::reset()
    {
        _previousHeight = 0.0f;
        _bHasPrevious   = SW_FALSE;
        _bPlanted       = SW_FALSE;
    }
} // namespace sw
