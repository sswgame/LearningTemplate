#include "pch.h"

#include "Engine/Data/Serialization/Serializer/ObjectReadSession.h"

#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Data/Serialization/Serializer/SerializePostReadEntry.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"

namespace sw
{
    SW_DEFINE_REGISTRY( SerializePostReadEntry::getEntries, LockedRegistrationList<const SerializePostReadEntry>, RegistrationOrder::Insertion )

    namespace
    {
        /// @brief 담는 버퍼의 첫 용량(바이트)입니다. 컴포넌트 칸 대부분이 이 안이라 버퍼가 자라지 않습니다.
        constexpr size_t kInitialByteCapacity = 256;

        /// @brief 이 스레드에서 지금 열린 이어 읽는 세션들이 함께 쓰는 버퍼입니다. 주인은 가장 바깥 세션이라 스레드에 힙이 남지 않습니다.
        thread_local vector<uint8>* t_pSharedBytes = nullptr;

        uint64 getOrphanByteCount( const SchemaOrphanValue& orphan )
        {
            return orphan._binary.size() + orphan._text.size() + orphan._writtenName.size();
        }
    } // namespace

    bool ObjectReadSession::appendOrphan( vector<SchemaOrphanValue>& outListOrphan, SchemaOrphanValue&& orphan )
    {
        bool   bAllowed  = kOrphanLimits.allowsCounted( outListOrphan.size() + 1 );
        uint64 byteCount = getOrphanByteCount( orphan );
        for ( size_t index = 0; bAllowed && index < outListOrphan.size(); ++index )
        {
            byteCount += getOrphanByteCount( outListOrphan[index] );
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
        if ( bContinuesAfterUnreadable == false )
            return;
        if ( t_pSharedBytes == nullptr )
            t_pSharedBytes = &_ownedBytes;
        _pBytesBeforeRead = t_pSharedBytes;
        _bytesStart       = _pBytesBeforeRead->size();
    }

    ObjectReadSession::~ObjectReadSession()
    {
        if ( _pBytesBeforeRead == nullptr )
            return;
        // 세션은 스택 객체라 안쪽이 먼저 닫힌다. 바깥이 담은 앞부분은 그대로 남긴다.
        if ( _pBytesBeforeRead == &_ownedBytes )
            t_pSharedBytes = nullptr;
        else
            _pBytesBeforeRead->resize( _bytesStart );
    }

    bool ObjectReadSession::beginField( const PropertyInfo& prop )
    {
        if ( _bContinuesAfterUnreadable == SW_FALSE )
            return true;
        _pKeptProperty         = &prop;
        _bKeptOwnedPointerList = prop._bIsContainer == SW_TRUE && ValueSerializer::isOwnedPointerElementType( prop._container._elementTypeName );
        _pBytesBeforeRead->resize( _bytesStart );
        // 소유 포인터 목록은 담지 않는다 — 되돌리면 컴포넌트를 새로 만든다. 읽다 말면 `restoreValueBeforeRead` 가 실패다.
        if ( _bKeptOwnedPointerList == SW_TRUE )
            return true;
        if ( _pBytesBeforeRead->capacity() == 0 )
            _pBytesBeforeRead->reserve( kInitialByteCapacity );
        if ( PropertySerializer::writePropertyBinary( prop, ObjectAddress{ _instance.get() }, *_pBytesBeforeRead, _context ) )
            return true;
        SW_LOG_ERROR_ID( "ObjectReadSession.ValueBeforeReadCannot", "%#::%# (%#): the value before the read cannot be kept, so a failed read could not be undone - the object is not read", _typeInfo._name.c_str(),
                         prop._name.c_str(), prop._typeName.c_str() );
        _bRejected = SW_TRUE;
        return false;
    }

    bool ObjectReadSession::restoreValueBeforeRead()
    {
        if ( _pKeptProperty == nullptr ) // beginField 를 먼저 부른다
            ::sw::internal::LowLevelReportUtil::reportContractViolation( SW_FUNCTION_SIGNATURE );
        if ( _bKeptOwnedPointerList == SW_TRUE )
        {
            SW_LOG_ERROR_ID( "ObjectReadSession.OwnedPointerListCould", "%#::%# (%#): the owned pointer list could not be read and is half filled - the object is not read", _typeInfo._name.c_str(),
                             _pKeptProperty->_name.c_str(), _pKeptProperty->_typeName.c_str() );
            return false;
        }
        // 이 빌드가 방금 쓴 바이트라 되읽지 못하면 코덱의 결함이다 — 읽다 만 값을 받지 않고 멈춘다. 읽기 전 값은 검사한 적이 없어 범위를 보지 않는다.
        SerializeContext restoreContext = _context;
        restoreContext.setRestoringValueBeforeRead();
        // 되읽는 동안 안쪽 세션이 함께 쓰는 버퍼를 키울 수 있어 사본을 읽는다(실패한 칸만 지난다).
        const uint8* const  pShared = _pBytesBeforeRead->data();
        const vector<uint8> bytes( pShared + _bytesStart, pShared + _pBytesBeforeRead->size() );
        if ( PropertySerializer::applyPropertyBinary( *_pKeptProperty, _instance, bytes.data(), bytes.size(), restoreContext ) == FieldReadResult::Read )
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
        if ( result == FieldReadResult::Read )
            return;
        _bFieldError = SW_TRUE;
        if ( result != FieldReadResult::FieldFailed )
            _bRejected = SW_TRUE;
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
        const uint32 overflowIndex = static_cast<uint32>( propIndex - kInlineMatchedBits );
        if ( _overflowMatched.size() <= overflowIndex )
            _overflowMatched.resize( overflowIndex + 1 );
        _overflowMatched.set( overflowIndex );
    }

    bool ObjectReadSession::isMatched( const size_t propIndex ) const
    {
        if ( propIndex < kInlineMatchedBits )
            return ( _matchedBits & ( 1ULL << propIndex ) ) != 0;
        const uint32 overflowIndex = static_cast<uint32>( propIndex - kInlineMatchedBits );
        return overflowIndex < _overflowMatched.size() && _overflowMatched.test( overflowIndex );
    }

    void ObjectReadSession::applyDefaultsToUnmatched() const
    {
        const PropertyListView listProp = _typeInfo.getProperties();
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
        SerializePostReadEntry::apply( _typeInfo._fullyQualifiedName.view(), _instance.get() );
    }
} // namespace sw
