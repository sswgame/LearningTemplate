/**
 * @file XMLElementReadResult.h
 * @brief 원소 표 읽기(`XMLElementRow` 표)의 결과입니다. 읽은 수와 틀린 원소 수를 함께 들고, 틀린 원소가 하나라도 있으면 실패로 판정합니다.
 * @details 수는 비공개다. 읽은 수만 골라 넘기면 틀린 행을 뺀 채 로드가 성공한다. 언리얼 `UDataTable` 가져오기 · 유니티 `ScriptableObject` 검증처럼 틀린 행이 있는 표는 받지 않는다.
 *          이 헤더에는 형식과 선언만 둔다. 카탈로그 헤더의 `loadRoot` 선언과 테스트의 `loadFromDetachedText` 는 형식의 정의를 봐야 하는데, 표 읽기 몸통은 XML 헤더를 끌어온다.
 *          몸통은 `XMLElementValueRead.h` 에 있고, 표를 읽는 `.cpp` 는 그쪽을 include 한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Foundation/Reflection/ReflectionMacros.h"

#include <type_traits>

namespace sw
{
    class ValidationContext;
    class XMLNode;
    struct XMLSourceText;
    struct XMLElementValueRead;

    /**
     * @struct XMLElementRow
     * @brief 표의 줄 하나(원소 한 종류)입니다. `of` 가 칸의 형식으로 읽기를 고릅니다.
     * @details 칸(또는 칸 안의 칸을 따라간 경로)은 @p TValueRead 의 `read` 로 읽고, `bool ( const XMLNode&, ValidationContext& )` 멤버 함수와
     *          `bool ( TReader&, const XMLNode&, ValidationContext& )` 함수는 손 읽기다.
     *          원소 이름이 열린 집합인 줄(UI 문서의 위젯 형식 이름)은 이름 대신 받는 함수로 고른다(`accepting`).
     *          카탈로그 헤더가 칸 선언 옆에 원소 이름을 적으므로(`XMLElementFieldList`) 이 헤더는 XML 헤더를 끌어오지 않는다.
     */
    template <typename TReader, typename TValueRead = XMLElementValueRead>
    struct XMLElementRow
    {
        using ReadFunction       = bool ( * )( TReader&, const XMLNode&, ValidationContext& );
        using AcceptNameFunction = bool ( * )( const utf8* pName ); ///< `XMLNode::AcceptNameFunction` 과 같은 모양이다(이 헤더는 XML 헤더를 끌어오지 않는다)

        const utf8*            _pName;     ///< 원소 이름. 받는 함수 줄이면 nullptr
        AcceptNameFunction     _pfnAccept; ///< 이름 대신 원소를 고르는 함수. 이름 줄이면 nullptr
        ReadFunction           _pRead;
        uint8                  _bCounted  : 1;
        uint8                  _bOnce     : 1;
        uint8                  _bRequired : 1;
        [[maybe_unused]] uint8 _reserved  : 5;

        /** @brief 칸(또는 칸 안의 칸을 따라간 경로)이나 손 읽기 함수를 읽는 줄입니다. */
        template <auto pFirst, auto... listRest>
        [[nodiscard]] static constexpr XMLElementRow of( const utf8* pName )
        {
            return XMLElementRow{ pName, nullptr, &readThrough<pFirst, listRest...>, SW_TRUE, SW_FALSE, SW_FALSE, 0 };
        }
        /** @brief 이름이 @p pfnAccept 를 지나는 원소를 손 읽기 함수 @p pRead 로 읽는 줄입니다. 이름 줄을 먼저 보므로 표 끝에 둔다. */
        template <auto pRead>
        [[nodiscard]] static constexpr XMLElementRow accepting( AcceptNameFunction pfnAccept )
        {
            return XMLElementRow{ nullptr, pfnAccept, &readThrough<pRead>, SW_TRUE, SW_FALSE, SW_FALSE, 0 };
        }
        /** @brief 표 앞에서 이미 읽은 원소의 이름입니다. 모르는 원소로 알리지 않고 세지 않습니다. */
        [[nodiscard]] static constexpr XMLElementRow known( const utf8* pName )
        {
            return XMLElementRow{ pName, nullptr, &readNothing, SW_FALSE, SW_FALSE, SW_FALSE, 0 };
        }
        /** @brief 읽어도 항목 수로 세지 않는 줄입니다(규칙 · 곡선처럼 그것만 있으면 빈 파일인 원소). */
        [[nodiscard]] constexpr XMLElementRow uncounted() const { return XMLElementRow{ _pName, _pfnAccept, _pRead, SW_FALSE, _bOnce, _bRequired, 0 }; }
        /** @brief 한 번만 적는 줄입니다(섹션 하나). 두 번 적으면 표가 오류로 알린다(`Xml.RepeatedElement`). */
        [[nodiscard]] constexpr XMLElementRow once() const { return XMLElementRow{ _pName, _pfnAccept, _pRead, _bCounted, SW_TRUE, _bRequired, 0 }; }
        /**
         * @brief 반드시 한 번 적는 줄입니다(규칙 섹션). 없으면 표가 오류로 알리고(`Xml.RequiredElementMissing`) 두 번 적어도 오류다.
         * @details 값이 데이터에만 있는 섹션이 빠진 파일이 C++ 기본값으로 열리지 않게 한다. 이름 줄에만 쓴다.
         */
        [[nodiscard]] constexpr XMLElementRow required() const { return XMLElementRow{ _pName, _pfnAccept, _pRead, _bCounted, SW_TRUE, SW_TRUE, 0 }; }

        /** @brief 이름 @p pName 의 원소가 이 줄의 것이면 true 입니다. 이름 줄은 `XMLNode::isSameName` 으로 비교한다. */
        [[nodiscard]] bool isRowElement( const utf8* pName ) const;
        /** @brief @p node 와 그 뒤 형제 가운데 이 줄의 첫 원소입니다. 없으면 빈 노드입니다. */
        [[nodiscard]] XMLNode findFrom( XMLNode node ) const;

    private:
        [[nodiscard]] static bool readNothing( TReader&, const XMLNode&, ValidationContext& ) { return true; }
        template <auto pFirst, auto... listRest>
        [[nodiscard]] static bool readThrough( TReader& reader, const XMLNode& node, ValidationContext& context );
        template <auto pFirst, auto... rests, typename TObject>
        [[nodiscard]] static auto& findMember( TObject& object );
    };

    template <typename TField>
    struct XMLElementFieldTraits;

    template <typename TValue, typename TOwner>
    struct XMLElementFieldTraits<TValue TOwner::*>
    {
        using ValueType = TValue;
    };

    /** @brief 멤버 포인터 @p pField 가 가리키는 칸의 형식입니다. */
    template <auto pField>
    using XMLElementFieldValue = typename XMLElementFieldTraits<decltype( pField )>::ValueType;

    /**
     * @class XMLElementFieldList
     * @brief 읽는 형식(카탈로그 · 읽기 구조체)이 칸을 선언하는 줄에 그 칸의 원소 이름을 함께 적는 목록입니다. 칸을 더할 때 고치는 곳은 선언 한 줄이다(표 · 생성자에 다시 적지 않는다).
     * @details `add` 들은 칸의 줄을 목록에 올리고 그 칸의 빈 값을 돌려준다. 그래서 칸의 초기값 자리에 적고, 이 목록 멤버는 그 칸들보다 앞에 선언한다.
     *          칸이 아니라 함수가 읽는 원소(손 읽기)만 `with( 표 )` 로 잇는다. 표 순서로 읽으면 칸이 손 읽기보다 먼저다(손 읽기가 읽은 칸을 찾아본다).
     *          C# `[XmlElement( "Ghost" )]` · 언리얼 `UPROPERTY` 처럼 이름이 칸 옆에 있다.
     *          `add` 들의 몸통은 `XMLElementValueRead.h` 에 있어, 이 목록을 든 형식의 생성자는 그 헤더를 보는 `.cpp` 에 둔다(`X::X() = default;`).
     * @code
     *     XMLCatalogFieldList<GhostCatalog> _elementRows{};
     *     GhostFlashlightDef             _flashlight{ _elementRows.add<&GhostCatalog::_flashlight>( "Flashlight" ) };
     *     GameCatalog<GhostDef>          _ghostCatalog{ _elementRows.add<&GhostCatalog::_ghostCatalog>( "Ghost" ) };
     * @endcode
     */
    template <typename TReader, typename TValueRead = XMLElementValueRead>
    class XMLElementFieldList
    {
    public:
        using Row = XMLElementRow<TReader, TValueRead>;

        /** @brief 칸 @p pField 를 원소 @p pName 으로 읽습니다. 읽은 수에 든다. */
        template <auto pField>
        [[nodiscard]] XMLElementFieldValue<pField> add( const utf8* pName );
        /** @brief `add` 와 같고 읽은 수에 들지 않습니다(`XMLElementRow::uncounted`). */
        template <auto pField>
        [[nodiscard]] XMLElementFieldValue<pField> addUncounted( const utf8* pName );
        /** @brief 읽은 수에 들지 않고 한 번만 적는 원소입니다(`XMLElementRow::once`). */
        template <auto pField>
        [[nodiscard]] XMLElementFieldValue<pField> addOnce( const utf8* pName );
        /** @brief 읽은 수에 들지 않고 반드시 한 번 적는 원소입니다(`XMLElementRow::required`). */
        template <auto pField>
        [[nodiscard]] XMLElementFieldValue<pField> addRequired( const utf8* pName );

        /** @brief 칸 줄 뒤에 손 읽기 표 @p arrReadRow 를 이은 목록입니다. */
        template <size_t Count>
        [[nodiscard]] XMLElementFieldList with( const Row ( &arrReadRow )[Count] ) const;

        [[nodiscard]] const Row* begin() const { return _listRow.data(); }
        [[nodiscard]] const Row* end() const { return _listRow.data() + _listRow.size(); }

    private:
        template <auto pField>
        [[nodiscard]] XMLElementFieldValue<pField> addRow( const Row& row );

    private:
        vector<Row> _listRow{};
    };

    /**
     * @class XMLElementReadResult
     * @brief 표 읽기의 결과입니다. 엔진 읽기는 `isClean`, 항목이 있어야 하는 카탈로그 루트 읽기는 `isLoaded` 로 판정하고, 문맥의 오류로 판정하는 읽기는 `relayTo` 로 넘깁니다.
     * @details 표로 적을 수 없는 손 읽기(원소 이름이 노드 종류인 재귀 트리)만 `makeCounted` 로 두 수를 함께 싣는다.
     */
    REFLECT( DevReflect )
    class [[nodiscard]] SW_API XMLElementReadResult
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 표를 읽기 전에 멈춘 읽기(루트 속성 · 필수 데이터가 틀림)의 결과입니다. 까닭은 부른 쪽이 문맥에 적는다. */
        [[nodiscard]] static constexpr XMLElementReadResult makeFailed() { return XMLElementReadResult{ 0, 1, 0 }; }
        /** @brief 표로 적을 수 없는 손 읽기의 결과입니다. 읽은 수만으로는 성공을 만들 수 없게 틀린 원소 수를 함께 받는다. */
        [[nodiscard]] static constexpr XMLElementReadResult makeCounted( uint32 loadedCount, uint32 failedCount ) { return XMLElementReadResult{ loadedCount, failedCount, 0 }; }

        /**
         * @brief 원소 @p parent 의 자식을 적힌 순서대로 읽습니다. 이름은 `XMLNode::isSameName` 으로 비교합니다.
         * @details @p elements 는 `XMLElementRow` 의 배열이나 칸 줄 목록(`XMLElementFieldList`)이다.
         *          표에 없는 이름은 `Xml.UnknownElement`, `once` 줄을 두 번 적으면 `Xml.RepeatedElement` 이고 모두 실패로 셉니다.
         *          이름 오류는 @p source 로 그 원소의 `경로:줄:` 을 단다(원문이 없으면 경로만). 기본값이 없어 원문을 빠뜨리려면 `XMLSourceText{}` 를 적어야 한다.
         *          한 문맥에 여러 파일을 모으는 읽기(외형)는 경로와 그 파일 원문을 함께 넘긴다.
         */
        template <typename TReader, typename TRows>
        [[nodiscard]] static XMLElementReadResult readChildren( TReader& reader, const XMLNode& parent, ValidationContext& context, const TRows& elements,
                                                                const XMLSourceText& source );
        /** @brief `readChildren` 의 표 순서 버전입니다. 파일 안의 순서와 상관없이 앞 줄을 먼저 다 읽는다(뒤 줄이 앞 줄의 결과를 찾아보는 정의). */
        template <typename TReader, typename TRows>
        [[nodiscard]] static XMLElementReadResult readChildrenInTableOrder( TReader& reader, const XMLNode& parent, ValidationContext& context,
                                                                            const TRows& elements, const XMLSourceText& source );
        /**
         * @brief 원소 @p node 하나를 표에서 이름이 맞는 줄로 읽습니다. 부모 없이 받은 원소(문서 루트 이름으로 데이터 종류를 고르는 묶음)가 씁니다.
         * @details 표에 없는 이름은 `Xml.UnknownElement` 이고 실패로 셉니다. 줄은 @p source 로 단다(`readChildren` 과 같다).
         */
        template <typename TReader, typename TRows>
        [[nodiscard]] static XMLElementReadResult readElement( TReader& reader, const XMLNode& node, ValidationContext& context, const TRows& elements,
                                                               const XMLSourceText& source );

        /** @brief 틀린 원소(읽지 못함 · 모르는 이름 · 되풀이 · 빠진 필수 원소)가 없습니다. */
        [[nodiscard]] constexpr bool isClean() const { return _failedCount == 0; }
        /** @brief 틀린 원소가 없고 세는 원소(`uncounted` 가 아닌 줄)를 하나 이상 읽었습니다. 항목이 있어야 하는 읽기(카탈로그 루트)가 쓴다. */
        [[nodiscard]] constexpr bool isLoaded() const { return isClean() && _loadedCount > 0; }
        /** @brief 읽기에 성공한 원소 중 세는 줄의 수입니다. 로그 · 테스트에만 쓴다. 성공 판정은 `isClean` · `isLoaded` 다. */
        [[nodiscard]] constexpr uint32 getLoadedCount() const { return _loadedCount; }
        /**
         * @brief 판정을 @p context 의 오류로 하는 읽기(한 문맥에 여러 원소 · 여러 파일의 오류를 모아 끝에서 한 번 판정한다)가 결과를 넘기고 끝냅니다. 결과를 `(void)` 로 버리지 않는다.
         * @details 틀린 원소의 까닭은 표와 줄 읽기가 이미 @p context 에 적었으므로 다시 적지 않는다. 틀린 원소가 있는데 이 읽기가 @p context 에 오류를 하나도 더하지 않았을 때만
         *          (줄 읽기가 까닭을 적지 않고 false 를 돌려줬다) `Xml.ElementReadFailed` 를 적어, 문맥만 보는 판정이 그 실패를 놓치지 않게 한다.
         *          읽기 앞의 오류 수와 견준다 — 여러 파일을 모으는 문맥에 앞 읽기의 오류가 있어도 이 읽기의 말없는 실패가 묻히지 않는다.
         */
        void relayTo( ValidationContext& context ) const;

    private:
        constexpr XMLElementReadResult( uint32 loadedCount, uint32 failedCount, int32 errorCountBefore )
            : _loadedCount{ loadedCount }
            , _failedCount{ failedCount }
            , _errorCountBefore{ errorCountBefore }
        {
        }

        /** @brief 표 읽기가 시작하는 빈 결과입니다. `relayTo` 가 견줄 @p context 의 지금 오류 수를 싣는다. */
        [[nodiscard]] static XMLElementReadResult makeStarted( const ValidationContext& context );

        /** @brief 표에 없는 이름의 원소, 두 번 적은 `once` 원소, 빠진 `required` 원소를 모두 알리고 그 수만큼 실패로 세어 시작합니다. */
        template <typename TRows>
        [[nodiscard]] static XMLElementReadResult validateNames( const XMLNode& parent, ValidationContext& context, const TRows& elements,
                                                                 const XMLSourceText& source );
        template <typename TReader, typename TValueRead>
        static void addResult( XMLElementReadResult& inoutResult, const XMLElementRow<TReader, TValueRead>& element, bool bRead );
        /** @brief @p parent 아래 표에 없는 원소 @p node 를 @p context 에 오류로 적습니다(`Xml.UnknownElement`, 줄은 @p node 의 줄). @p hint 는 글 끝에 붙는 비슷한 이름이다. */
        static void reportUnknown( ValidationContext& context, const XMLSourceText& source, const XMLNode& parent, const XMLNode& node, string_view hint );
        /** @brief 부모 없이 받은 원소 @p node 가 표에 없다고 @p context 에 오류로 적습니다(`Xml.UnknownElement`). */
        static void reportUnknownRoot( ValidationContext& context, const XMLSourceText& source, const XMLNode& node, string_view hint );
        /**
         * @brief 한 번만 적는 줄에 맞는 원소 @p first · @p second 가 둘 다 있다고 @p second 의 줄로 @p context 에 오류로 적습니다(`Xml.RepeatedElement`). 둘째 것이 앞의 값을 말없이 덮지 않게 한다.
         * @details 받는 함수 줄(`accepting`)은 이름이 다른 두 원소가 맞을 수 있어 두 이름을 함께 적는다.
         */
        static void reportRepeated( ValidationContext& context, const XMLSourceText& source, const XMLNode& parent, const XMLNode& first, const XMLNode& second );
        /** @brief 반드시 적는 줄의 원소 @p pName 이 @p parent 아래 없다고 @p parent 의 줄로 @p context 에 오류로 적습니다(`Xml.RequiredElementMissing`). */
        static void reportMissing( ValidationContext& context, const XMLSourceText& source, const XMLNode& parent, const utf8* pName );

    private:
        uint32 _loadedCount; ///< 읽기에 성공한 원소 중 세는 줄(`uncounted` 가 아닌 줄)의 수
        PROPERTY( NoSave )
        uint32 _failedCount;      ///< 읽지 못한 원소, 모르는 이름의 원소, 되풀이한 `once` 원소, 빠진 `required` 원소의 수
        int32  _errorCountBefore; ///< 읽기를 시작할 때 문맥에 있던 오류 수. 문맥 없이 만든 결과(`makeFailed` · `makeCounted`)는 0 이라 문맥에 오류가 하나도 없을 때만 `relayTo` 가 적는다
    };
} // namespace sw
