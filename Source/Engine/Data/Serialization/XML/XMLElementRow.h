/**
 * @file XMLElementRow.h
 * @brief 원소 표의 줄(`XMLElementRow`)과, 칸 선언 옆에 원소 이름을 적는 줄 목록(`XMLElementFieldList`)의 선언입니다.
 * @details 카탈로그 헤더가 칸 옆에 원소 이름을 적으므로 XML 헤더를 끌어오지 않는다. 몸통은 `XMLElementValueRead.h` 에 있고, 표를 읽는 `.cpp` 가 그쪽을 include 한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include <type_traits>

namespace sw
{
    class ValidationContext;
    class XMLNode;
    struct XMLElementValueRead;

    /**
     * @struct XMLElementRow
     * @brief 표의 줄 하나(원소 한 종류)입니다. `of` 가 칸의 형식으로 읽기를 고릅니다.
     * @details 칸(또는 칸 안의 칸을 따라간 경로)은 @p TValueRead 의 `read` 로 읽고, `bool ( const XMLNode&, ValidationContext& )` 멤버 함수와
     *          `bool ( TReader&, const XMLNode&, ValidationContext& )` 함수는 손 읽기다.
     *          원소 이름이 열린 집합인 줄(UI 문서의 위젯 형식 이름)은 이름 대신 받는 함수로 고른다(`accepting`).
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
} // namespace sw
