/**
 * @file FormatUpgradeStep.h
 * @brief 종류 · 타입이 판을 든 형식(XML 에셋 · 리플렉션 본문)의 판 올림 사슬입니다 — n → n+1 순수 함수를 등록하고(`SW_ASSET_FORMAT_UPGRADE` · `SW_TYPE_VERSION_PATCH`) 읽는 쪽이 지금 판까지 한 판씩 올립니다.
 * @details 세이브 · 상태 바이트는 단계를 선언 자신이 들고(`StateFormatDesc`), 쿠킹본 · 캐시는 올리지 않고 다시 만든다(`FormatDesc`). 이 둘만 판이 밖(종류 정의 · 생성 코드)에 있어 단계를 이름으로 잇는다.
 *          빠진 단계는 오류다 — 옛 판을 그대로 읽거나 기본값으로 채우는 폴백은 없다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Registry/NamedEntryRegistry.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 판 올림이 다루는 데이터의 자리입니다. 종류 이름은 자리마다 따로 센다. */
    ENUM()
    enum class FormatUpgradeDomain : uint8
    {
        AssetXML, ///< XML 에셋 — 종류 이름은 `AssetTypeDesc::_name`, 판은 루트의 `formatVersion`
        /**
         * 리플렉션 타입 하나의 본문 — 종류 이름은 타입 정규 이름(`TypeInfo::_fullyQualifiedName`), 판은 `REFLECT( Version = N )`(`TypeMetadata::getVersion`).
         * 판은 그릇이 아니라 타입에 있다: 이 타입을 싣는 곳(상태 바이트의 `StateIO::reflected` 본문, 서비스 레코드)마다 같은 사슬이 돈다(ezEngine GraphPatch 의 타입 판 자리).
         * 바이트는 그 타입 본문의 머리 뒤부터다 — 상태 본문은 아카이브 끝까지(바깥 칸이 붙는다), 레코드는 레코드 끝까지. 단계는 `SW_TYPE_VERSION_PATCH` 로 건다.
         */
        ReflectedType,
    };

    /**
     * @class FormatUpgradePayload
     * @brief 한 단계가 제자리에서 고치는 데이터입니다. 자리마다 만드는 함수가 하나라 자리와 데이터가 어긋난 조합(바이트 없는 리플렉션 본문)을 만들 수 없습니다.
     * @details `FormatUpgradeStep::upgrade` 는 자리를 이 값에서 읽어 그 자리의 단계만 부른다. 그래서 단계 안의 `getRoot` · `getBytes` 는 늘 제 자리의 데이터다.
     */
    class FormatUpgradePayload
    {
    public:
        [[nodiscard]] static FormatUpgradePayload forAssetXML( const XMLNode& root ) { return FormatUpgradePayload{ FormatUpgradeDomain::AssetXML, root, nullptr }; }
        [[nodiscard]] static FormatUpgradePayload forReflectedType( vector<uint8>& bytes ) { return FormatUpgradePayload{ FormatUpgradeDomain::ReflectedType, XMLNode{}, &bytes }; }

        [[nodiscard]] FormatUpgradeDomain getDomain() const { return _domain; }
        /** @brief 에셋 루트입니다(`AssetXML` 자리의 단계만 부른다). */
        [[nodiscard]] XMLNode& getRoot()
        {
            SW_ASSERT( _domain == FormatUpgradeDomain::AssetXML && "only an AssetXML step reads the root" );
            return _root;
        }
        /** @brief 본문 바이트입니다(`ReflectedType` 자리의 단계만 부른다). */
        [[nodiscard]] vector<uint8>& getBytes()
        {
            SW_ASSERT( _domain == FormatUpgradeDomain::ReflectedType && "only a ReflectedType step reads the bytes" );
            return *_pBytes;
        }

    private:
        FormatUpgradePayload( FormatUpgradeDomain domain, const XMLNode& root, vector<uint8>* pBytes )
            : _domain{ domain }
            , _root{ root }
            , _pBytes{ pBytes }
        {
        }

    private:
        FormatUpgradeDomain _domain;
        XMLNode             _root;
        vector<uint8>*      _pBytes;
    };

    /** @brief n → n+1 순수 함수입니다. 데이터만 보고 고치며, 고치지 못하면 false 입니다(사슬이 멈추고 읽기가 실패한다). */
    using FormatUpgradeFunction = bool ( * )( FormatUpgradePayload& payload );
    /**
     * @struct FormatUpgradeStep
     * @brief 판 올림 단계 하나(등록 항목)와 그 표입니다. 문자열과 함수는 등록한 이미지의 정적 저장소에 있습니다.
     * @details 모듈을 내리면 그 모듈의 단계도 빠집니다. 같은 (자리, 종류, 판) 두 번 등록은 거절합니다.
     */
    struct SW_API FormatUpgradeStep
    {
        FormatUpgradeDomain   _domain;      ///< 데이터의 자리
        const utf8*           _pType;       ///< 종류 이름
        uint32                _fromVersion; ///< 이 판을 `_fromVersion + 1` 로 올린다
        FormatUpgradeFunction _pFunction;   ///< 올리는 함수

        static constexpr const utf8* kEntryType = "Format upgrade step";

        /** @brief 중복 검사 이름(`<자리>:<종류>:<판>`)입니다. 같은 (자리, 종류, 판) 두 번 등록은 이 이름이 겹쳐 거절된다. */
        string getEntryName() const;
        bool   isEntryValid() const { return _pType != nullptr && _pType[0] != '\0' && _pFunction != nullptr; }
        /** @brief 등록 목록입니다(등록 순서). Engine 이미지의 함수 정적이라 게임 모듈이 바뀌어도 남는다. 올리기 · 내리기는 `NamedEntryRegistry` 다. */
        static RegistrationList<const FormatUpgradeStep>& getEntries();

        /**
         * @brief @p payload 를 @p fromVersion 에서 @p toVersion 까지 한 판씩 올립니다. 자리는 @p payload 의 것이고, 같은 판이면 아무것도 하지 않고 true 입니다.
         * @return 새 판에서 옛 판으로(내리기) · 빠진 단계 · 단계 실패면 종류와 판을 적은 오류를 남기고 false 입니다(데이터는 중간 판일 수 있으니 쓰지 않는다).
         */
        [[nodiscard]] static bool upgrade( string_view type, uint32 fromVersion, uint32 toVersion, FormatUpgradePayload& payload );

        /**
         * @brief 바이트 형식 @p format 의 판 @p fromVersion 본문 @p inoutBody(머리 뒤)를 지금 판까지 올립니다. 같은 판이면 그대로 true 입니다.
         * @details 단계는 형식이 든다(`StateFormatDesc::_pSteps`). 단계가 `Archive` 를 받아 형식(층 0)이 아니라 이 층에 둔다.
         * @return 새 판(내리기) · 단계 실패면 오류를 남기고 false 입니다(@p inoutBody 는 중간 판일 수 있다 — 쓰지 않는다).
         */
        [[nodiscard]] static bool upgrade( const StateFormatDesc& format, uint32 fromVersion, vector<uint8>& inoutBody );
        /** @brief 단계 하나로 @p inoutBody 의 앞 칸을 다시 쓰고 읽지 않은 나머지를 그대로 붙입니다(`SW_TYPE_VERSION_PATCH` 가 부른다). */
        [[nodiscard]] static bool runStep( FormatDescUpgradeFunction pStep, vector<uint8>& inoutBody );
    };

    /** @brief `SW_*_FORMAT_UPGRADE` 가 두는 정적 등록자입니다. */
    SW_DEFINE_NAMED_ENTRY_AUTO_REGISTER( FormatUpgradeAutoRegister, FormatUpgradeStep );
} // namespace sw

/**
 * @brief XML 에셋 종류 @p typeName(`AssetTypeDesc::_name`)의 판 @p fromVersion → @p toVersion 단계를 등록합니다(.cpp 의 파일 범위, `namespace sw` 안).
 *        @p toVersion 은 @p fromVersion + 1 이어야 한다(한 단계씩 — 건너뛰는 단계는 컴파일 오류). @p id 는 정적 이름을 만드는 식별자입니다.
 */
#define SW_ASSET_FORMAT_UPGRADE( id, typeName, fromVersion, toVersion, pFunction )                             \
    static_assert( ( toVersion ) == ( fromVersion ) + 1, "a format upgrade step raises exactly one version" ); \
    SW_STATIC_REGISTRATION( formatUpgrade, ::sw::FormatUpgradeStep, ::sw::FormatUpgradeAutoRegister, id, ::sw::FormatUpgradeDomain::AssetXML, typeName, fromVersion, pFunction )

/**
 * @brief 리플렉션 타입 @p typeFullyQualifiedName(`"sw::LevelProgress"` — `TypeInfo::_fullyQualifiedName` 과 같은 글)의 판 @p fromVersion → @p toVersion 패치 @p pFunction(`FormatDescUpgradeFunction`)을 등록합니다.
 * @details 판은 타입의 `REFLECT( Version = N )` 한 곳이다. 패치는 옛 판 본문에서 자기 칸만 읽어 다음 판 칸으로 쓴다(읽지 않은 꼬리는 그대로 붙는다).
 *          이 타입을 싣는 모든 그릇이 같은 사슬을 탄다 — `StateIO::reflected` 의 상태 본문과 `ServiceRecordUtil` 의 영속 레코드.
 *          ezEngine `ezGraphPatch`(타입 이름 + 판마다 패치 하나, 그릇이 아니라 타입마다)를 바이트 본문에 둔 자리다. 규칙은 `SW_ASSET_FORMAT_UPGRADE` 와 같다.
 */
#define SW_TYPE_VERSION_PATCH( id, typeFullyQualifiedName, fromVersion, toVersion, pFunction )                 \
    static_assert( ( toVersion ) == ( fromVersion ) + 1, "a format upgrade step raises exactly one version" ); \
    SW_STATIC_REGISTRATION( formatUpgrade, ::sw::FormatUpgradeStep, ::sw::FormatUpgradeAutoRegister, id, ::sw::FormatUpgradeDomain::ReflectedType, typeFullyQualifiedName, fromVersion, +[]( ::sw::FormatUpgradePayload& payload ) -> bool { return ::sw::FormatUpgradeStep::runStep( pFunction, payload.getBytes() ); } )
