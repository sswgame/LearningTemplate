#include "pch.h"

#include "Engine/Serialization/Serializer/ObjectReadSession.h"

#include "Core/Log/Logger.h"

#include "Engine/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Serialization/Serializer/SerializePostReadEntry.h"
#include "Engine/Serialization/Serializer/ValueSerializer.h"

namespace sw
{
    SW_DEFINE_LOCKED_REGISTRATION_LIST( SerializePostReadEntry::getEntries, const SerializePostReadEntry, "SerializePostReadEntry", RegistrationOrder::Insertion, true )

    namespace
    {
        struct ObjectReadSessionInternal
        {
            static uint64 getOrphanByteCount( const SchemaOrphanValue& orphan ) { return orphan._listBinary.size() + orphan._text.size() + orphan._writtenName.size(); }
        };
    } // namespace

    bool ObjectReadSession::appendOrphan( vector<SchemaOrphanValue>& outListOrphan, SchemaOrphanValue&& orphan )
    {
        using Internal   = ObjectReadSessionInternal;
        bool   bAllowed  = kOrphanLimits.allowsCounted( outListOrphan.size() + 1 );
        uint64 byteCount = Internal::getOrphanByteCount( orphan );
        for ( size_t index = 0; bAllowed && index < outListOrphan.size(); ++index )
        {
            byteCount += Internal::getOrphanByteCount( outListOrphan[index] );
        }
        bAllowed = bAllowed && kOrphanLimits.allowsByteCount( byteCount );
        if ( bAllowed == false )
        {
            SW_LOG_ERROR_ID( "Serialization.TooManyOrphans", "unknown or unreadable fields exceed %# entries or %# bytes at '%#' - the object is not read", kOrphanLimits._maxCount,
                             kOrphanLimits._maxByteCount, orphan.getDisplayName() );
            return false;
        }
        outListOrphan.push_back( std::move( orphan ) );
        return true;
    }

    bool ObjectReadSession::keepOrphan( SchemaOrphanValue&& orphan ) const
    {
        return _pOutListOrphan == nullptr || appendOrphan( *_pOutListOrphan, std::move( orphan ) );
    }

    ObjectReadSession::ObjectReadSession( const MutableObjectAddress instance, const TypeInfo& typeInfo, const SerializeContext& context, vector<SchemaOrphanValue>* pOutListOrphan,
                                          const bool bContinuesAfterUnreadable )
        : _instance{ instance }
        , _typeInfo{ typeInfo }
        , _context{ context }
        , _pOutListOrphan{ pOutListOrphan }
        , _bContinuesAfterUnreadable{ bContinuesAfterUnreadable ? SW_TRUE : SW_FALSE }
        , _bKeptOwnedPointerList{ SW_FALSE }
        , _bFieldError{ SW_FALSE }
        , _bForbiddenField{ SW_FALSE }
        , _bRejected{ SW_FALSE }
    {
    }

    bool ObjectReadSession::beginField( const PropertyInfo& prop )
    {
        if ( _bContinuesAfterUnreadable == SW_FALSE )
            return true;
        _pKeptProperty         = &prop;
        _bKeptOwnedPointerList = prop._bIsContainer == SW_TRUE && ValueSerializer::isOwnedPointerElementType( prop._elementTypeName );
        _bytesBeforeRead.clear();
        // 소유 포인터 목록은 담지 않는다 — 되돌리면 컴포넌트를 새로 만든다. 읽다 말면 `restoreValueBeforeRead` 가 실패다.
        if ( _bKeptOwnedPointerList == SW_TRUE )
            return true;
        if ( PropertySerializer::writePropertyBinary( prop, ObjectAddress{ _instance.get() }, _bytesBeforeRead, _context ) )
            return true;
        SW_LOG_ERROR_ID( "PropertyReadRollback.ValueBeforeReadCannot", "%#::%# (%#): the value before the read cannot be kept, so a failed read could not be undone - the object is not read", _typeInfo._name.c_str(),
                         prop._name.c_str(), prop._typeName.c_str() );
        _bRejected = SW_TRUE;
        return false;
    }

    bool ObjectReadSession::restoreValueBeforeRead()
    {
        if ( _pKeptProperty == nullptr ) // beginField 를 먼저 부른다
            ::sw::internal::reportContractViolation( SW_FUNCTION_SIGNATURE );
        if ( _bKeptOwnedPointerList == SW_TRUE )
        {
            SW_LOG_ERROR_ID( "PropertyReadRollback.OwnedPointerListCould", "%#::%# (%#): the owned pointer list could not be read and is half filled - the object is not read", _typeInfo._name.c_str(),
                             _pKeptProperty->_name.c_str(), _pKeptProperty->_typeName.c_str() );
            return false;
        }
        // 이 빌드가 방금 쓴 바이트라 되읽지 못하면 코덱의 결함이다 — 읽다 만 값을 받지 않고 멈춘다. 읽기 전 값은 검사한 적이 없어 범위를 보지 않는다.
        SerializeContext restoreContext = _context;
        restoreContext.setRestoringValueBeforeRead();
        if ( PropertySerializer::applyPropertyBinary( *_pKeptProperty, _instance, _bytesBeforeRead.data(), _bytesBeforeRead.size(), restoreContext ) == FieldReadResult::Read )
        {
            if ( _pKeptProperty->_bIsBitField == SW_FALSE ) // 비트필드는 범위가 없다(주소도 없다)
                _listRestored.push_back( RestoredPropertyValue{ _pKeptProperty->getRawPointer( _instance.get() ), _pKeptProperty } );
            return true;
        }
        SW_LOG_ERROR_ID( "Serialization.RestoreFailed", "%#::%# (%#): the value before the failed read could not be put back - the object is not read", _typeInfo._name.c_str(),
                         _pKeptProperty->_name.c_str(), _pKeptProperty->_typeName.c_str() );
        return false;
    }

    void ObjectReadSession::finishNestedField( const FieldReadResult result )
    {
        switch ( result )
        {
            case FieldReadResult::Read:
            {
                return;
            }
            case FieldReadResult::FieldFailed:
            {
                _bFieldError = SW_TRUE;
                return;
            }
            case FieldReadResult::ObjectRejected:
            {
                _bFieldError = SW_TRUE;
                _bRejected   = SW_TRUE;
                return;
            }
        }
    }

    void ObjectReadSession::rejectForbidden( const PropertyInfo& prop )
    {
        PropertySerializer::reportForbiddenProperty( _typeInfo, prop );
        _bForbiddenField = SW_TRUE;
    }

    void ObjectReadSession::markMatched( const size_t propIndex )
    {
        if ( propIndex < kInlineMatchedBits )
        {
            _matchedBits |= 1ULL << propIndex;
            return;
        }
        const size_t wordIndex = propIndex / kInlineMatchedBits - 1;
        if ( _listMatchedWord.size() <= wordIndex )
            _listMatchedWord.resize( wordIndex + 1, 0 );
        _listMatchedWord[wordIndex] |= 1ULL << ( propIndex % kInlineMatchedBits );
    }

    bool ObjectReadSession::isMatched( const size_t propIndex ) const
    {
        if ( propIndex < kInlineMatchedBits )
            return ( _matchedBits & ( 1ULL << propIndex ) ) != 0;
        const size_t wordIndex = propIndex / kInlineMatchedBits - 1;
        return wordIndex < _listMatchedWord.size() && ( _listMatchedWord[wordIndex] & ( 1ULL << ( propIndex % kInlineMatchedBits ) ) ) != 0;
    }

    void ObjectReadSession::applyDefaultsToUnmatched() const
    {
        const PropertyListView listProp = _typeInfo.getPropertiesWithBase();
        for ( size_t propIndex = 0; propIndex < listProp.size(); ++propIndex )
        {
            if ( isMatched( propIndex ) || PropertySerializer::shouldSerializeProperty( _typeInfo, listProp[propIndex], _context ) == false )
                continue;
            PropertySerializer::applyPropertyDefault( listProp[propIndex], _instance );
        }
    }

    FieldReadResult ObjectReadSession::finish() const
    {
        // 금지된 필드는 소프트 읽기에서도 실패다 — orphan 으로 넘기면 경고 한 줄로 사라진다. 바깥 칸도 이것을 칸 실패로 낮추지 않는다.
        if ( _bForbiddenField == SW_TRUE || _bRejected == SW_TRUE )
            return FieldReadResult::ObjectRejected;
        if ( _bContinuesAfterUnreadable == SW_FALSE && _bFieldError == SW_TRUE )
            return FieldReadResult::FieldFailed;
        applyPostReadHandler();
        return FieldReadResult::Read;
    }

    void ObjectReadSession::applyPostReadHandler() const
    {
        const SerializePostReadEntry* pEntry = SerializePostReadRegistry::find( _typeInfo._name.view() );
        if ( pEntry != nullptr )
            pEntry->_pPostRead( _instance.get() );
    }
} // namespace sw
