/**
 * @file SerializeContext.h
 * @brief 타입별 커스텀 바이너리/텍스트 직렬화 핸들러와 직렬화 설정을 담는 SerializeContext 입니다.
 */
#pragma once
#include "Core/Base/Macros.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Data/Serialization/Serializer/SerializePurpose.h"

namespace sw
{
    struct TypeInfo;
    enum class ReflectBuiltinIndex : uint8; // 정의는 ReflectedValue.h — 이 머리는 그 표를 끌지 않는다

    class TypeRegistry;

    /**
     * @class SerializeContext
     * @brief 직렬화 한 번에 쓰는 설정 묶음입니다. 저장 목적(`SerializePurpose`, 필수), 타입별 커스텀 바이너리/텍스트 핸들러, 키 정책,
     *        소유 포인터 팩토리, 모르는 원소를 맡는 함수를 듭니다.
     */
    class SW_API SerializeContext
    {
    public:
        using BinaryWriteFunction = Delegate<void( const void* pValuePointer, vector<uint8>& outListBuffer )>;
        using BinaryReadFunction  = Delegate<bool( void* pValuePointer, const uint8* pData, size_t size, size_t& offset )>;

        using TextWriteFunction = Delegate<string( const void* pValuePointer )>;
        using TextReadFunction  = Delegate<bool( void* pValuePointer, string_view valueString )>;
        /** @brief 텍스트 writer 가 두 값에서 같은 글을 내는지를 글을 만들지 않고 답합니다. */
        using TextEqualFunction = Delegate<bool( const void* pValuePointerA, const void* pValuePointerB )>;

        using OwnedPointerCreateFunction = void* ( * )( void* pOuter, const hashed_string& typeName );
        using RuntimeTypeInfoFunction    = const TypeInfo* ( * )( const void* pInstance );

        /**
         * @brief 등록되지 않은 타입의 다형 원소 하나의 원문입니다(모듈이 안 뜬 컴포넌트 · 지운 타입).
         * @details 읽을 때 맡기고(`keepOpaqueElement`), 쓸 때 같은 형식이면 원문 그대로 다시 쓴다(`tryGetOpaqueElement`) — 건너뛰면 다음 저장에서
         *          영영 사라진다(유니티는 "Missing Script" 로 들고 있다 그대로 쓴다).
         */
        struct OpaqueElementView
        {
            string_view     _typeName;
            SerializeFormat _format{ SerializeFormat::XML };
            string_view     _text;              ///< XML 원소 · JSON 원소(`{ "타입": { … } }`) 원문
            const uint8*    _pBytes{ nullptr }; ///< 바이너리 본문(이름 · 크기 머리 뒤)
            size_t          _byteCount{ 0 };
        };
        /** @brief 모르는 원소를 맡습니다. 맡았으면 true 입니다. 상태가 온 파일 이름처럼 읽기마다 다른 값을 들 수 있게 델리게이트입니다. */
        using OpaqueElementKeepFunction = Delegate<bool( void* pOuter, const OpaqueElementView& element )>;
        /** @brief 이 원소가 맡아 둔 원소인지 묻습니다. 그렇다면 원문을 채우고 true 입니다. */
        using OpaqueElementTryGetFunction = bool ( * )( const void* pElement, OpaqueElementView& outElement );

        // ------------------------------------------------------------------------------
        // 1) 수명: 목적은 필수(키는 언제나 대소문자를 무시해 맞춘다 — `hashed_string::matchesWrittenName`)
        // ------------------------------------------------------------------------------
        /** @brief 목적 @p purpose 의 빈 문맥(핸들러 없음)을 만듭니다. 내장 핸들러가 필요하면 `getDefault` · `deriveFromDefault` 를 씁니다. */
        explicit SerializeContext( SerializePurpose purpose ) noexcept
            : _mapHandler{}
            , _pBuiltinHandlers{}
            , _pTypeRegistry{ nullptr }
            , _pOuterInstance{ nullptr }
            , _pOwnedPointerCreateFn{ nullptr }
            , _pRuntimeTypeInfoFn{ nullptr }
            , _opaqueKeepFn{}
            , _pOpaqueTryGetFn{ nullptr }
            , _purpose{ purpose }
            , _bSkipUnknownProperties{ SW_FALSE }
            , _bSkipUnreadableProperties{ SW_FALSE }
            , _bRestoringValueBeforeRead{ SW_FALSE }
            , _bWriteEmptyValues{ SW_FALSE }
            , _bSchemaLayout{ SW_FALSE }
            , _reservedFlags{ 0 } {}

        // ------------------------------------------------------------------------------
        // 2) 핸들러 등록 · 키 정책
        // ------------------------------------------------------------------------------
        /** @brief 바이너리 읽기/쓰기 커스텀 핸들러를 등록합니다. */
        void registerBinaryHandler( const hashed_string& typeName, BinaryWriteFunction writeFn, BinaryReadFunction readFn );
        /** @brief 텍스트 읽기/쓰기 커스텀 핸들러를 등록합니다. @p equalFn 은 비교를 글 없이 하는 값 형식만 주며, 다시 등록하면 writer 와 함께 바뀝니다. */
        void registerTextHandler( const hashed_string& typeName, TextWriteFunction writeFn, TextReadFunction readFn, TextEqualFunction equalFn = {} );
        /**
         * @brief 저장 글 하나로 읽고 쓰는 값 형식 @p T 의 텍스트 핸들러를 `T::kTypeName` 으로 등록합니다. 쓰기는 `T::toText`, 읽기는 `bool T::assign( string_view )`,
         *        비교는 `bool T::hasSameText( const T& ) const`(두 값의 `toText` 가 같은지)다.
         * @details 에셋 참조 · 데이터 경로 · 카탈로그 키 · 에셋 태그가 쓴다. 상태 코덱(`StateIO::textValue`)도 같은 두 함수라 데이터 글과 상태 글이 갈리지 않는다.
         */
        template <typename T>
        void registerTextValue()
        {
            registerTextHandler(
                hashed_string( T::kTypeName ), []( const void* pValuePointer )
            { return static_cast<const T*>( pValuePointer )->toText(); },
                []( void* pValuePointer, string_view valueString )
            { return static_cast<T*>( pValuePointer )->assign( valueString ); },
                []( const void* pValuePointerA, const void* pValuePointerB )
            { return static_cast<const T*>( pValuePointerA )->hasSameText( *static_cast<const T*>( pValuePointerB ) ); } );
        }

        /**
         * @brief 바이너리 엄격 읽기가 타입에 없는 이름의 필드를 건너뛰고 계속할지 설정합니다. 켜면 (타입, 이름)마다 한 번 경고하고, 끄면(기본) 읽기가 실패합니다.
         * @details 같은 컨텍스트가 중첩 구조체 · 컨테이너 원소 · 맵 키까지 내려가므로 모든 깊이에서 같은 정책입니다. 혼합 빌드 사이의 메시지와 캐시는 이것만 켭니다
         *          (`MixedBuildCodec::getReadContext`).
         */
        SerializeContext& setSkipUnknownProperties( bool bSkip )
        {
            _bSkipUnknownProperties = bSkip ? SW_TRUE : SW_FALSE;
            return *this;
        }

        /**
         * @brief 바이너리 엄격 읽기가 타입에 있는데 값을 읽지 못한 필드(모르는 열거자, 변환할 수 없게 바뀐 타입)를 건너뛰고 계속할지 설정합니다.
         * @details 켜면 그 필드는 지금 값 그대로 두고 (타입, 필드)마다 한 번 경고합니다. 끄면(기본) 읽기가 실패합니다. 값이 기본값으로 조용히 남으므로
         *          지운 필드를 버려도 되는 저장 상태(오브젝트 상태)만 켭니다. 혼합 빌드 사이의 메시지는 켜지 않습니다(모르는 열거자를 기본값으로 받게 됩니다).
         */
        SerializeContext& setSkipUnreadableProperties( bool bSkip )
        {
            _bSkipUnreadableProperties = bSkip ? SW_TRUE : SW_FALSE;
            return *this;
        }

        /**
         * @brief `setSkipUnknownProperties` 와 `setSkipUnreadableProperties` 를 함께 정하는 축약입니다(오브젝트 상태).
         * @details 바이너리의 버전 붙은 읽기에서는 두 플래그가 모두 켜졌을 때만 같은 버전의 orphan 정책이 `SchemaOrphanPolicy::Ignore` 가 됩니다. 버전이 다른 데이터는 켜도 거절합니다.
         */
        SerializeContext& setAllowUnknownProperties( bool bAllow )
        {
            setSkipUnknownProperties( bAllow );
            return setSkipUnreadableProperties( bAllow );
        }

        /**
         * @brief 읽기 실패 되돌리기(`ObjectReadSession::finishField`) 전용 문맥으로 만듭니다 — 구조체 칸의 읽기 공통 끝이 `Min` · `Max` 를 보지 않는다.
         * @details 되돌리는 바이트는 방금 같은 객체에서 쓴 읽기 전 값이다. 파일 값이 아니라 검사한 적이 없고, 기본값 없이 파일에만 값이 있는 형식(`EngineConfig::_render`)의
         *          새 객체는 0 이라 범위 밖이다 — 검사하면 되돌리기가 실패해 모르는 키 하나가 "범위 밖 · 되돌리지 못함" 으로 바뀌어 알려졌다.
         *          열거 칸의 끝 표식(`Count`)도 같은 까닭으로 이 문맥에서만 읽힌다(`ValueSerializer` 의 열거 바이너리 읽기).
         */
        SerializeContext& setRestoringValueBeforeRead()
        {
            _bRestoringValueBeforeRead = SW_TRUE;
            return *this;
        }

        /**
         * @brief 쓰기가 생략을 허락한 빈 칸(`PROPERTY( SkipIfEmpty )`)도 씁니다 — 저장 입구에 넘기는 빼지 않은 짝(`AssetSaveText`)을 만들 때만 켠다.
         * @details 빈 칸을 빼면 "그대로" 와 "비움" 을 글만으로 가릴 수 없다(조건이 정한 칸을 비운 편집이 조건에 들지 않는다).
         */
        SerializeContext& setWriteEmptyValues( bool bWrite )
        {
            _bWriteEmptyValues = bWrite ? SW_TRUE : SW_FALSE;
            return *this;
        }

        /**
         * @brief 바이너리를 프로퍼티 이름 · 형식 태그 없이 배치 차례로 쓰고(중첩 객체까지), 그 스트림을 받습니다 — 쿠킹 상태의 저작 문맥만 켠다. 켠 읽기는 태그 스트림도 받는다(머리로 가린다).
         *        끈 읽기에 배치 스트림이 오면 모르는 버전으로 거절한다.
         * @details 배치가 다른 빌드는 읽지 못한다(다시 쿠킹한다). 세이브 · 스냅숏 · 메시지처럼 빌드가 바뀌어도 읽어야 하는 데이터는 켜지 않는다
         *          (언리얼 쿠킹본의 unversioned property serialization, 유니티 플레이어 빌드의 TypeTree 제거와 같은 자리).
         */
        SerializeContext& setSchemaLayout( bool bSchemaLayout )
        {
            _bSchemaLayout = bSchemaLayout ? SW_TRUE : SW_FALSE;
            return *this;
        }

        // ------------------------------------------------------------------------------
        // 3) 조회: 타입 이름 → 등록된 writer/reader
        // ------------------------------------------------------------------------------
        /** @brief 등록된 바이너리 writer 를 찾습니다. */
        const BinaryWriteFunction* findBinaryWriter( const hashed_string& typeName ) const;
        /** @brief 등록된 바이너리 reader 를 찾습니다. */
        const BinaryReadFunction* findBinaryReader( const hashed_string& typeName ) const;
        /** @brief 등록된 텍스트 writer 를 찾습니다. */
        const TextWriteFunction* findTextWriter( const hashed_string& typeName ) const;
        /** @brief 등록된 텍스트 reader 를 찾습니다. */
        const TextReadFunction* findTextReader( const hashed_string& typeName ) const;
        /** @brief 텍스트 writer 를 등록한 칸의 비교 함수입니다. writer 가 비교 함수 없이 등록됐으면 nullptr 입니다. */
        const TextEqualFunction* findTextEqual( const hashed_string& typeName ) const;
        /**
         * @brief 내장형 색인으로 고르는 처리기입니다 — 프로퍼티에 묶은 사실(`ReflectValueBinding`)이 쓰는 길이라 이름 해시 조회가 없습니다(배열 한 칸).
         * @details 표는 문맥마다 다르다 — 자기 표 먼저, 없으면 빌려 온 표다(이름 조회와 같은 순서). 내장형이 아닌 이름(`ReflectedAny` 등)은 이름으로 찾는다.
         */
        const BinaryWriteFunction* findBinaryWriter( ReflectBuiltinIndex builtinIndex ) const;
        const BinaryReadFunction*  findBinaryReader( ReflectBuiltinIndex builtinIndex ) const;
        const TextWriteFunction*   findTextWriter( ReflectBuiltinIndex builtinIndex ) const;
        const TextReadFunction*    findTextReader( ReflectBuiltinIndex builtinIndex ) const;
        /** @brief 레지스트리를 따로 준 문맥이면 true 입니다 — 프로퍼티에 묶은 사실은 엔진 레지스트리의 것이라 이 문맥은 이름으로 찾는다. */
        bool hasCustomTypeRegistry() const noexcept { return _pTypeRegistry != nullptr; }
        /** @brief 타입에 없는 이름의 필드를 건너뛰고 계속하는지(`setSkipUnknownProperties`) 반환합니다. */
        bool shouldSkipUnknownProperties() const { return _bSkipUnknownProperties == SW_TRUE; }
        /** @brief 타입에 있는데 값을 읽지 못한 필드를 건너뛰고 계속하는지(`setSkipUnreadableProperties`) 반환합니다. */
        bool shouldSkipUnreadableProperties() const { return _bSkipUnreadableProperties == SW_TRUE; }
        /** @brief 읽기 실패 되돌리기 문맥(`setRestoringValueBeforeRead`)이면 true 입니다 — 선언된 범위를 보지 않는다. */
        bool isRestoringValueBeforeRead() const { return _bRestoringValueBeforeRead == SW_TRUE; }
        /** @brief 생략을 허락한 빈 칸도 쓰는지(`setWriteEmptyValues`) 반환합니다. */
        bool shouldWriteEmptyValues() const { return _bWriteEmptyValues == SW_TRUE; }
        /** @brief 바이너리를 배치 차례로 쓰고 받는지(`setSchemaLayout`) 반환합니다. */
        bool usesSchemaLayout() const { return _bSchemaLayout == SW_TRUE; }
        /**
         * @brief 저장 목적입니다. 만들 때 정하고 바꾸지 않습니다.
         * @details 목적이 쓰지 않는 필드는 읽을 때도 지금 값 그대로다(기본값을 채우지 않는다). 세이브는 옵트인 타입의 나머지 필드를, 저작 읽기는 `RuntimeState` 를 덮지 않는다.
         */
        SerializePurpose getPurpose() const { return _purpose; }

        /**
         * @brief 타입 · enum 을 찾을 레지스트리를 정합니다. nullptr 이면 엔진 전역 레지스트리입니다(기본).
         * @details 직렬화의 깊은 경로(`ValueSerializer`)는 전역을 직접 부르지 않고 이 컨텍스트에게 묻는다. 테스트는 자기 레지스트리를
         *          넣어 전역 등록 상태와 떨어진 채로 직렬화를 돌린다. 레지스트리는 이 컨텍스트로 직렬화하는 동안 살아 있어야 한다.
         */
        SerializeContext& setTypeRegistry( const TypeRegistry* pTypeRegistry )
        {
            _pTypeRegistry = pTypeRegistry;
            return *this;
        }

        /** @brief 이 컨텍스트가 타입 · enum 을 찾는 레지스트리입니다(`setTypeRegistry`, 없으면 엔진 전역). */
        const TypeRegistry& getTypeRegistry() const;

        /** @brief 소유 포인터 팩토리에 넘길 outer(소유자) 인스턴스를 설정합니다. */
        SerializeContext& setOuterInstance( void* pOuter )
        {
            _pOuterInstance = pOuter;
            return *this;
        }

        /** @brief `vector<T*>` 등 소유 포인터 원소를 만들 팩토리를 설정합니다. */
        SerializeContext& setOwnedPointerFactory( OwnedPointerCreateFunction createFn )
        {
            _pOwnedPointerCreateFn = createFn;
            return *this;
        }

        /** @brief 소유 포인터 인스턴스의 런타임 TypeInfo 를 조회할 함수를 설정합니다. */
        SerializeContext& setRuntimeTypeInfoFn( RuntimeTypeInfoFunction typeInfoFn )
        {
            _pRuntimeTypeInfoFn = typeInfoFn;
            return *this;
        }

        /**
         * @brief 파일에 적힌 타입 이름 @p writtenName 으로 팩토리가 소유 포인터 인스턴스를 만들고, 그 타입을 @p pOutType 에 둡니다.
         * @details 이름은 찾기만 한다(`hashed_string::findInterned`). 파일의 이름을 intern 하면 전역 이름 표가 파일 크기만큼 는다.
         *          모르는 타입이거나 팩토리가 없거나 만들지 못하면 nullptr 이고 @p pOutType 도 nullptr 이다.
         */
        void* createOwnedPointer( string_view writtenName, const TypeInfo*& pOutType ) const;

        /** @brief 인스턴스의 런타임 TypeInfo 입니다. 조회 함수를 설정하지 않았거나 함수가 건너뛰기로 답하면 nullptr 입니다. */
        const TypeInfo* findRuntimeTypeInfo( const void* pInstance ) const
        {
            if ( _pRuntimeTypeInfoFn == nullptr || pInstance == nullptr )
                return nullptr;
            return _pRuntimeTypeInfoFn( pInstance );
        }

        /** @brief 모르는 다형 원소를 맡고(읽기) 다시 쓰는(쓰기) 함수 쌍을 설정합니다(`OpaqueElementView`). */
        SerializeContext& setOpaqueElementHandlers( OpaqueElementKeepFunction keepFn, OpaqueElementTryGetFunction tryGetFn )
        {
            _opaqueKeepFn    = std::move( keepFn );
            _pOpaqueTryGetFn = tryGetFn;
            return *this;
        }

        /** @brief 모르는 원소를 맡깁니다. 맡을 곳이 없거나 거절하면 false — 부르는 쪽은 건너뜁니다. */
        bool keepOpaqueElement( const OpaqueElementView& element ) const
        {
            return _opaqueKeepFn.isBound() && _opaqueKeepFn( _pOuterInstance, element );
        }

        /** @brief @p pElement 가 맡아 둔 원소면 원문을 채우고 true 입니다. */
        bool tryGetOpaqueElement( const void* pElement, OpaqueElementView& outElement ) const
        {
            return _pOpaqueTryGetFn != nullptr && pElement != nullptr && _pOpaqueTryGetFn( pElement, outElement );
        }

        /** @brief 목적 @p purpose 의 기본 전역 직렬화 컨텍스트(내장 핸들러 표 한 벌을 빌림)를 반환합니다. 목적마다 하나씩 있습니다. */
        static const SerializeContext& getDefault( SerializePurpose purpose );

        /**
         * @brief 목적 @p purpose 의 기본 컨텍스트의 핸들러를 빌려 쓰는 빈 컨텍스트를 만듭니다.
         *
         * `SerializeContext context = getDefault( purpose );` 는 등록된 핸들러 이름 표(`unordered_map`)를 통째로
         * 복사합니다. 객체 하나당 659 ns 였고, 씬 로드는 그것을 씬 오브젝트마다 합니다(4000 개면 2.6 ms).
         * 표는 만들어진 뒤 바뀌지 않으므로 복사할 이유가 없습니다. 이쪽은 표를 가리키기만 하고,
         * 필요하면 자기 표에 더 등록합니다(조회는 자기 것 먼저, 없으면 빌려 온 쪽).
         */
        static SerializeContext deriveFromDefault( SerializePurpose purpose );

    private:
        /** @brief 내장 핸들러를 모두 등록한 표 문맥입니다. 프로그램에 한 벌이고 목적별 기본 문맥(`getDefault`)이 빌린다 — 처리기는 목적을 보지 않는다. */
        static const SerializeContext& getBuiltinContext();

        /** @brief 텍스트 writer 와 그 글의 비교 함수입니다. 한 칸이라 writer 를 덮으면 비교 함수도 함께 바뀐다. */
        struct TextWriter
        {
            TextWriteFunction _write;
            TextEqualFunction _equal;

            bool isBound() const { return _write.isBound(); }
        };

        /** @brief 형식 하나의 처리기 넷입니다. 등록하지 않은 칸은 묶이지 않은 채이고, 조회는 그 칸을 건너 빌려 온 문맥을 본다. */
        struct HandlerSlot
        {
            BinaryWriteFunction _binaryWriter;
            BinaryReadFunction  _binaryReader;
            TextWriter          _textWriter;
            TextReadFunction    _textReader;
        };
        /**
         * @brief 내장형 처리기의 색인 표입니다. 내장형 처리기를 등록한 문맥만 갖고, 등록한 내장형만 칸을 둔다(빌려 쓰는 문맥은 비어 있다). 사본끼리 나누고 등록할 때 떼어 낸다.
         * @details 처리기는 한 곳에만 둔다 — 내장형 이름은 이 표, 그 밖의 이름은 이름 맵(`_mapHandler`). 이름 조회는 내장형 이름을 색인으로 바꿔 표를 본다.
         */
        struct BuiltinHandlerTable;
        /** @brief @p typeName 의 처리기 칸입니다. 내장형이면 색인 표(없으면 만들고, 사본과 나누고 있으면 떼어 낸다), 그 밖은 이름 맵의 칸(없으면 더한다)입니다. */
        HandlerSlot& editHandlerSlot( const hashed_string& typeName );

    private:
        unordered_map<hashed_string, HandlerSlot> _mapHandler; ///< 내장형이 아닌 이름의 처리기
        shared_ptr<BuiltinHandlerTable>           _pBuiltinHandlers;
        /** @brief 자기 표에 없을 때 물어볼 곳입니다. 전역 내장 처리기 표(`getBuiltinContext`)라 수명은 프로그램 전체입니다. */
        const SerializeContext* _pHandlerFallback{ nullptr };
        /** @brief 타입 · enum 을 찾을 곳입니다. nullptr 이면 엔진 전역 레지스트리입니다. */
        const TypeRegistry*         _pTypeRegistry;
        void*                       _pOuterInstance;
        OwnedPointerCreateFunction  _pOwnedPointerCreateFn;
        RuntimeTypeInfoFunction     _pRuntimeTypeInfoFn;
        OpaqueElementKeepFunction   _opaqueKeepFn;
        OpaqueElementTryGetFunction _pOpaqueTryGetFn;
        SerializePurpose            _purpose;
        uint8                       _bSkipUnknownProperties    : 1;
        uint8                       _bSkipUnreadableProperties : 1;
        uint8                       _bRestoringValueBeforeRead : 1;
        uint8                       _bWriteEmptyValues         : 1;
        uint8                       _bSchemaLayout             : 1;
        [[maybe_unused]] uint8      _reservedFlags             : 3;
    };

} // namespace sw
