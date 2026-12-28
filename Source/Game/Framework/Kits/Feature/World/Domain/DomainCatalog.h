/**
 * @file DomainCatalog.h
 * @brief 영역 선포의 정의입니다(`*.domain.xml`). 참가자를 새 세계(하위 레벨)로 옮기는지, 제자리에 볼륨만 세우는지와 반경 · 시간 · 우선순위를 데이터로 정합니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Reference/DataPath.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 영역이 참가자를 어디에 두는지입니다. */
    ENUM()
    enum class DomainMode : uint8
    {
        NewWorld, ///< 참가자를 하위 레벨로 연 새 세계로 옮긴다. 참가자가 아닌 것은 보이지도 부딪히지도 않는다
        InPlace,  ///< 지형을 그대로 두고 시전 자리에 경계만 세운다
    };

    /** @brief 영역 정의 하나입니다. */
    REFLECT()
    struct DomainDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string _name{};
        PROPERTY( Required )
        DomainMode _mode{ DomainMode::NewWorld };
        PROPERTY( Required, Min = 0.1, Units = m )
        float32 _radius{ 0.0f }; ///< 참가자를 고르는 반경이자 안에 선 사람이 지키는 경계(수평)
        PROPERTY( Units = s )
        Duration _duration{}; ///< 0 이면 시전자가 거둘 때까지
        PROPERTY()
        int32 _priority{ 0 }; ///< 다른 영역에 이미 든 대상은 더 높은 우선순위만 끌어간다
        PROPERTY()
        TagID _participantTag{}; ///< 반경 안에서 이 태그를 가진 것이 참가자다(시전자는 늘 참가자)
        PROPERTY()
        DataPath _scene; ///< 새 세계의 씬 에셋 id(`NewWorld` 만)
        PROPERTY()
        bool _bExitAllowed{ false }; ///< 경계를 넘어 스스로 나갈 수 있다
        PROPERTY( Min = 0.0 )
        float32 _timeScale{ 1.0f }; ///< 새 세계의 배속(세계 시계 기준, `NewWorld` 만)
        PROPERTY()
        bool _bPreload{ false }; ///< 디렉터가 선 동안 새 세계 씬의 파일을 미리 읽어 붙든다(`NewWorld` 만). 선포한 뒤 읽는 시간을 줄일 영역에만 켠다 — 씬마다 붙드는 메모리가 든다
    };

    /**
     * @class DomainCatalog
     * @brief `<DomainCatalog><Entry id="arena" name="Arena" mode="NewWorld" radius="6" scene="…"/></DomainCatalog>` 를 읽습니다.
     * @details `NewWorld` 는 `scene` 이 있어야 하고 반경은 0 보다 커야 한다. 하나라도 틀리면 파일 전체를 거절한다.
     */
    class SW_KIT_API DomainCatalog : public XMLCatalog<DomainCatalog>
    {
        friend class XMLCatalog<DomainCatalog>;

    public:
        static constexpr const utf8* kDataType = "domain"; ///< 데이터 종류 이름(팩 매니페스트의 `<Data type="domain">`)
        /** @brief 이 데이터 종류입니다(등록은 .cpp 의 공유 캐시 줄이 로더를 더한다). */
        static constexpr AssetTypeDesc kAssetType = AssetTypeDesc::makePackData( kDataType, {} );

        DomainCatalog();

        const DomainDef*         findEntry( const hashed_string& id ) const { return _catalog.find( id ); }
        const vector<DomainDef>& getEntries() const { return _catalog.getAll(); }

    private:
        static constexpr const utf8* kXMLRootName = "DomainCatalog"; ///< 루트 요소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );

    private:
        XMLCatalogFieldList<DomainCatalog> _elementRows{};
        GameCatalog<DomainDef>             _catalog{ _elementRows.add<&DomainCatalog::_catalog>( "Entry" ) };
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, DomainCatalog );
} // namespace sw
