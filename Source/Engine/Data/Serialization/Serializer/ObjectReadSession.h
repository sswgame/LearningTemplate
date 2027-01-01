/**
 * @file ObjectReadSession.h
 * @brief 객체 하나를 읽는 동안의 상태입니다. 세 형식(JSON · XML · 바이너리 태그 스트림)의 객체 읽기가 함께 씁니다.
 */
#pragma once
#include "Core/Container/DynamicBitset.h"
#include "Core/Serialization/ReadLimits.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Data/Serialization/Format/SchemaOrphanValue.h"
#include "Engine/Data/Serialization/Serializer/ContainerVisitor.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypedAddress.h"

namespace sw
{
    /**
     * @brief 소프트 읽기가 읽기 전 값으로 되돌린 칸 하나입니다(`ObjectReadSession` 이 담는다). 범위 검사가 이 칸을 보지 않는다.
     * @details 값 주소만으로는 구조체 칸과 그 첫 필드(오프셋 0)를 가르지 못해 프로퍼티를 함께 든다.
     */
    struct RestoredPropertyValue
    {
        const void*         _pValue{ nullptr };
        const PropertyInfo* _pProperty{ nullptr };

        [[nodiscard]] bool operator==( const RestoredPropertyValue& other ) const { return _pValue == other._pValue && _pProperty == other._pProperty; }
    };

    /**
     * @class ObjectReadSession
     * @brief 객체 하나를 읽는 세션입니다. 칸마다의 결과 처리(되돌리기 · orphan · 금지된 필드 · 객체째 실패), 읽은 칸 기록과 기본값 채우기, 끝 판정을 한 벌로 둡니다.
     * @details 언리얼 `FArchive` + `FLinkerLoad` 의 읽기 세션 자리다. 형식마다 다른 것은 토큰을 읽는 차례(JSON 은 파일의 키, XML 은 타입의 칸, 바이너리는 스트림의 태그)와
     *          모르는 칸 · 읽지 못한 칸의 정책뿐이고, 그것은 부르는 쪽 루프가 정한다.
     *          이어 읽는 세션(소프트 읽기, 읽지 못한 칸을 받는 엄격 읽기)은 칸을 읽기 전에 값을 이 빌드의 바이트(`PropertySerializer::writePropertyBinary`)로 담고,
     *          읽기가 실패하면 되읽는다. 컨테이너 · 구조체는 원소와 필드를 채운 뒤 끝에서 실패하므로 담지 않으면 읽다 만 값이 남는다.
     *          되돌리는 단위는 실패를 받은 칸 하나다. 구조체 칸 안의 실패는 안쪽 세션이 같은 규칙으로 안쪽 칸만 되돌린다.
     *          소유 포인터 목록은 담지 않는다. 되돌리면 팩토리가 컴포넌트를 새로 만들어 다른 객체가 되므로, 그 목록의 읽기가 실패하면 객체째 실패다.
     *          실패하면 객체째 버리는 엄격 읽기는 담지 않는다(담는 비용은 이어 읽는 읽기만 낸다).
     *          담는 버퍼는 스레드에서 가장 바깥의 이어 읽는 세션 것 하나다. 안쪽 세션은 그 뒤에 이어 쓴다 — 컴포넌트마다 버퍼를 새로 키우지 않는다.
     */
    class ObjectReadSession
    {
    public:
        /**
         * @param pOutListOrphan orphan 을 모을 곳입니다. 없으면(nullptr) `keepOrphan` 이 버립니다.
         * @param bContinuesAfterUnreadable 읽지 못한 칸을 되돌리고 이어 읽으면 true 입니다. false 면 그 칸은 칸 오류로만 남습니다.
         */
        ObjectReadSession( MutableObjectAddress instance, const TypeInfo& typeInfo, const SerializeContext& context, vector<SchemaOrphanValue>* pOutListOrphan,
                           bool bContinuesAfterUnreadable );
        /** @brief 담은 바이트를 바깥 세션이 쓰던 자리까지 되돌립니다. */
        ~ObjectReadSession();
        ObjectReadSession( const ObjectReadSession& )            = delete; // 안쪽 세션이 `_ownedBytes` 의 주소를 든다
        ObjectReadSession& operator=( const ObjectReadSession& ) = delete;

        // ------------------------------------------------------------------------------
        // 1) 칸 하나
        // ------------------------------------------------------------------------------
        /** @brief 칸 @p prop 를 읽기 전에 부릅니다. 이어 읽는 세션은 지금 값을 담습니다. 담지 못하면 오류를 남기고 객체째 실패로 표시한 뒤 false 입니다. */
        [[nodiscard]] bool beginField( const PropertyInfo& prop );
        /**
         * @brief `beginField` 로 연 칸의 읽기 결과를 받습니다.
         * @details `FieldFailed` 는 칸 오류다. 이어 읽는 세션은 그 칸을 읽기 전 값으로 되돌리고 @p keepOrphan(형식이 원문을 orphan 으로 남긴다)을 부른다.
         *          되돌리지 못하거나 @p keepOrphan 이 false 면 객체째 실패다. `ObjectRejected` 는 안쪽(구조체 칸, 컨테이너 원소인 구조체 · 컴포넌트)의 금지된 필드 · 되돌리지 못한 필드라 객체째 실패다.
         */
        template <typename KeepOrphanFn>
        void finishField( FieldReadResult result, KeepOrphanFn&& keepOrphan );
        /** @brief 안쪽 세션이 스스로 되돌리는 칸(구조체 칸)의 결과를 받습니다. 이 세션은 담지도 되돌리지도 않습니다. */
        void finishNestedField( FieldReadResult result );
        /** @brief 저작 파일에 있으면 안 되는 필드(`PropertySerializer::isForbiddenInFile`)를 알리고 표시합니다. 소프트 읽기에서도 객체째 실패다. */
        void rejectForbidden( const PropertyInfo& prop );
        /** @brief 칸 하나를 받지 못했다고 표시합니다(엄격 읽기의 모르는 키). */
        void markFieldError() { _bFieldError = SW_TRUE; }

        /** @brief 타입의 칸 목록(`getProperties`)에서 @p propIndex 번째 칸을 읽었다고 적습니다. */
        void markMatched( size_t propIndex );
        /** @brief 읽지 않은 칸을 선언된 기본값으로 채웁니다. 이 목적이 다루지 않는 칸(NoSave, 저작의 RuntimeState, 옵트인 세이브의 나머지)은 지금 값 그대로다. */
        void applyDefaultsToUnmatched() const;

        // ------------------------------------------------------------------------------
        // 2) orphan
        // ------------------------------------------------------------------------------
        /**
         * @brief 읽기 한 번(최상위 객체와 그 안쪽 객체 · 컨테이너)이 모으는 orphan 의 상한입니다. 개수는 목록 원소, 바이트는 원문(바이너리 · 글 · 적힌 이름)의 합이다.
         * @details 중첩은 세지 않는다(XML · JSON 문서 입구가 `ReadLimits::kMaxDocumentDepth` 로 묶는다). 몇 바이트짜리 모르는 칸 하나가 큰 orphan 항목이 되므로 개수를 따로 묶는다.
         *          개수 상한은 `appendOrphan` 의 바이트 셈(더할 때마다 목록 전체)이 상한 개수에서도 수백만 번 덧셈에 그치게 정했다.
         */
        static constexpr ReadLimits kOrphanLimits{ 4096, uint64{ 64 } << 20, 0 };

        /**
         * @brief orphan 하나를 @p outListOrphan 에 더합니다. 더하면 `kOrphanLimits` 를 넘으면 오류를 남기고 더하지 않은 채 false 입니다(부르는 쪽은 객체째 실패로 받는다).
         * @details 세 형식의 orphan 은 모두 이 함수로 목록에 든다. 안쪽 객체의 세션과 컨테이너 읽기가 vector 하나를 함께 쓰므로 바이트 합을 들 칸이 없어 더할 때마다 다시 센다.
         */
        [[nodiscard]] static bool appendOrphan( vector<SchemaOrphanValue>& outListOrphan, SchemaOrphanValue&& orphan );
        /** @brief orphan 하나를 모읍니다. 모을 곳이 없으면 버리고 true, 상한을 넘으면 false 입니다(`appendOrphan`). */
        [[nodiscard]] bool                       keepOrphan( SchemaOrphanValue&& orphan ) const;
        [[nodiscard]] vector<SchemaOrphanValue>* getOrphanList() const { return _pOutListOrphan; }

        // ------------------------------------------------------------------------------
        // 3) 상태와 끝 판정
        // ------------------------------------------------------------------------------
        [[nodiscard]] bool isRejected() const { return _bRejected == SW_TRUE; }
        [[nodiscard]] bool hasFieldError() const { return _bFieldError == SW_TRUE; }
        [[nodiscard]] bool shouldContinueAfterUnreadable() const { return _bContinuesAfterUnreadable == SW_TRUE; }
        /**
         * @brief 칸 결과를 모은 객체 결과입니다. 금지된 필드나 객체째 실패가 있으면 `ObjectRejected`, 이어 읽지 않는 세션에 칸 오류가 있으면 `FieldFailed` 입니다.
         * @details 선언된 범위(`PropertyConstraints::isReadAccepted`)는 여기서 보지 않는다. 부르는 쪽이 `getRestoredValues` 를 넘겨 읽기 공통 끝에서 본다.
         *          `Read` 면 형식의 읽은 뒤 처리기(`applyPostReadHandler`)를 부른 뒤 돌려준다 — 범위 · 읽기 검사가 불변식을 세운 값을 본다.
         */
        [[nodiscard]] FieldReadResult finish() const;
        /** @brief 이 객체 형식의 읽은 뒤 처리기(`SW_SERIALIZE_POST_READ`)를 부릅니다. `finish` 를 지나지 않는 읽기 끝(바이너리 배치 스트림)만 따로 부른다. */
        void applyPostReadHandler() const;
        /** @brief 지금까지 되돌린 칸입니다. 소프트 읽기 끝의 범위 검사(`PropertyConstraints::isWithinDeclaredRanges`)가 뺀다. */
        [[nodiscard]] const vector<RestoredPropertyValue>& getRestoredValues() const { return _listRestored; }

    private:
        [[nodiscard]] bool restoreValueBeforeRead();
        [[nodiscard]] bool isMatched( size_t propIndex ) const;

    private:
        /** @brief 읽은 칸 기록 가운데 할당 없이 드는 칸 수입니다(`uint64` 의 비트 수). 넘는 칸은 `_overflowMatched` 에 든다 — 객체 읽기마다 비트셋을 할당하지 않으려고 앞 64 칸만 따로 든다. */
        static constexpr size_t kInlineMatchedBits = 64;

        MutableObjectAddress          _instance;
        const TypeInfo&               _typeInfo;
        const SerializeContext&       _context;
        vector<SchemaOrphanValue>*    _pOutListOrphan;
        vector<RestoredPropertyValue> _listRestored{};
        vector<uint8>                 _ownedBytes{};                ///< 가장 바깥 세션일 때만 쓴다
        vector<uint8>*                _pBytesBeforeRead{ nullptr }; ///< 이어 읽는 세션이 함께 쓰는 버퍼(가장 바깥 세션의 `_ownedBytes`)
        size_t                        _bytesStart{ 0 };             ///< 이 세션의 바이트가 시작하는 자리. 앞은 바깥 세션들의 것이다
        DynamicBitset                 _overflowMatched{};
        uint64                        _matchedBits{ 0 };
        const PropertyInfo*           _pKeptProperty{ nullptr };
        uint8                         _bContinuesAfterUnreadable : 1;
        uint8                         _bKeptOwnedPointerList     : 1;
        uint8                         _bFieldError               : 1;
        uint8                         _bForbiddenField           : 1;
        uint8                         _bRejected                 : 1;
    };

    template <typename KeepOrphanFn>
    void ObjectReadSession::finishField( const FieldReadResult result, KeepOrphanFn&& keepOrphan )
    {
        finishNestedField( result );
        const bool bSkipField = result == FieldReadResult::FieldFailed && _bContinuesAfterUnreadable == SW_TRUE;
        if ( bSkipField == false )
            return;
        if ( restoreValueBeforeRead() == false || keepOrphan() == false )
            _bRejected = SW_TRUE;
    }
} // namespace sw
