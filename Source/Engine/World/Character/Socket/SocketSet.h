/**
 * @file SocketSet.h
 * @brief 소켓 에셋(`*.sockets.xml`)입니다. 본과 메시와 따로 둔 원본 데이터이며, 소켓 종류 테이블(`SocketTypeTable`)과 가상 본도 여기에 있습니다.
 * @details 임포트 산출물(`.mesh`, 스켈레톤)에 소켓을 넣으면 재임포트가 지우므로, 소켓은 사람이 고치는 별도 파일이고 임포트가 덮어쓰지 않는다
 *          (내보내기 도구는 파일이 없을 때만 처음 한 번 쓴다). 층은 스켈레톤, 메시(부품), 외형 순서이고, 위층이 같은 이름의 항목을
 *          적은 필드만 덮어쓴다(`applyOverride`). 2D 도 같은 에셋이며, 본이 Z 축으로만 돌 뿐이다.
 *
 *          XML 예:
 *          @code
 *          <SocketSet>
 *            <VirtualBone name="AimRef" from="hand_r" to="hand_l" weight="0.5"/>
 *            <Socket name="Muzzle" parent="barrel" type="Attach" translation="0 0 0.42" rotation="0 0 0" preview="engine/models/cube.mesh"/>
 *            <Socket name="Scabbard" parent="spine_01" type="Attach" translation="0.15 0 0" fallback="Belt.Hook"/>
 *            <Socket name="Belly" parent="spine_01" type="HitboxCenter" anchor="Surface" translation="0 0 0.12"/>
 *          </SocketSet>
 *          @endcode
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/Radians.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    struct CharacterBoneArray;

    class CharacterDataReader;
    class XMLNode;

    /**
     * @brief 소켓 종류 테이블입니다(부착 소켓, 접지점, 히트박스 중심, 락온 지점 등). 종류는 코드가 아니라 데이터 항목 하나입니다.
     * @details XML 형식은 `<SocketTypes><Type name="Attach"/><Type name="GroundPoint"/></SocketTypes>` 이다. 엔진 기본은 `engine/characters/default.socketkinds.xml` 이다.
     */
    class SW_API SocketTypeTable
    {
    public:
        /** @brief XML 텍스트에서 읽어 현재 테이블에 추가합니다. 모르는 속성이나 원소, 겹친 이름은 오류이며 false 를 반환합니다. */
        [[nodiscard]] bool loadFromDetachedText( string_view xmlText, string_view sourceName );
        /** @brief 에셋 파일에서 읽습니다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );
        /**
         * @brief 엔진 기본 종류 테이블을 읽습니다. 경로의 원본은 엔진 기본 에셋 표(`EngineDefaultAssets::_defaultSocketTypes`)입니다.
         * @details 표가 없으면 대신 쓸 경로가 없어 서브시스템 조회가 멈춘다. 읽지 못했으면 false 이고 오류는 로그에 남는다.
         */
        [[nodiscard]] bool loadDefault();
        /** @brief 종류 하나를 더합니다(이미 있으면 그대로). */
        void addType( const hashed_string& name );
        /** @brief 그 종류가 테이블에 있으면 true 를 반환합니다. */
        bool hasType( const hashed_string& name ) const;
        /** @brief 테이블의 종류들을 반환합니다. */
        const vector<hashed_string>& getTypes() const { return _listType; }

    private:
        void readRoot( const XMLNode& root, CharacterDataReader& reader );

    private:
        vector<hashed_string> _listType;
    };

    /** @brief 소켓이 무엇을 따라 움직이는가입니다. */
    ENUM()
    enum class SocketAnchor : uint8
    {
        Bone = 0, ///< 부모 본(또는 루트)을 따른다. 본 비율 보정(`BoneProportion`)이 그대로 옮긴다.
        Surface,  ///< 바인드할 때 가장 가까운 표면 점에 묶이고, 체형 모프가 표면을 옮기면 같이 옮겨진다.
    };

    /**
     * @brief `<Socket>` 의 칸입니다(`<SocketTypes><Type name>` 은 `name` 하나라 `_name` 만 쓴다). 회전은 도 단위 오일러(피치, 요, 롤)이고 읽은 뒤 쿼터니언으로 옮긴다.
     * @details 소켓은 덮어쓰기 층이라 어느 칸을 적었는지가 뜻이다 — 적지 않은 칸은 비어 있고(`optional`), 적은 칸이 표시(`SocketFieldBit`)가 된다.
     *          `fallback` 은 이름이 하나라도 있으면 적은 것이다(빈 목록으로 아래 층의 후보를 지우지 않는다).
     */
    REFLECT()
    struct SW_API SocketParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{};
        PROPERTY()
        optional<hashed_string> _parent{};
        PROPERTY()
        optional<hashed_string> _type{};
        PROPERTY( Units = m )
        optional<float3> _translation{};
        PROPERTY()
        optional<EulerAngles> _rotation{};
        PROPERTY()
        optional<float3> _scale{};
        PROPERTY()
        optional<string> _preview{};
        PROPERTY( Name = "fallback" )
        vector<hashed_string> _listFallback{};
        PROPERTY()
        optional<SocketAnchor> _anchor{};
    };

    /** @brief `<SocketTypes><Type>` 의 칸입니다. */
    REFLECT()
    struct SW_API SocketTypeParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{};
    };

    /** @brief 소켓 종류 파일 루트(`<SocketTypes>`)입니다. */
    REFLECT()
    struct SW_API SocketTypesRootParams
    {
        REFLECT_BODY();

        PROPERTY( RepeatedElement, Name = "Type" )
        vector<SocketTypeParams> _listType{};
    };

    /** @brief 덮어쓰기 층에서 "이 필드를 적었다"를 나타내는 비트입니다. */
    struct SocketFieldBit
    {
        static constexpr uint16 kParent      = 1u << 0;
        static constexpr uint16 kType        = 1u << 1;
        static constexpr uint16 kTranslation = 1u << 2;
        static constexpr uint16 kRotation    = 1u << 3;
        static constexpr uint16 kScale       = 1u << 4;
        static constexpr uint16 kPreview     = 1u << 5;
        static constexpr uint16 kFallback    = 1u << 6;
        static constexpr uint16 kAnchor      = 1u << 7;
        static constexpr uint16 kAll         = 0xFFu;
    };

    /**
     * @brief 소켓 항목 하나입니다. 부모가 비면 메시(유닛) 루트입니다.
     * @details 후보 목록(`_listFallback`)이 있으면 해석할 때 그 이름들 중 처음 있는 소켓으로 간다(벨트의 걸이가 없으면 자기 위치로 간다). 후보가 없으면 자기 위치를 쓴다.
     */
    struct SW_API SocketDef
    {
        hashed_string         _name{};
        hashed_string         _parent{};
        hashed_string         _type{};
        string                _previewMesh{};
        vector<hashed_string> _listFallback{};
        quaternion            _rotation{};
        float3                _translation{};
        float3                _scale{ 1.0f };
        uint16                _fieldMask{ SocketFieldBit::kAll };
        SocketAnchor          _anchor{ SocketAnchor::Bone };

        /** @brief 부모 기준 로컬 변환입니다. */
        float4x4 makeLocalTransform() const;
    };

    /**
     * @brief 두 본 사이를 따라가는 가상 본입니다(IK와 조준 기준이며 언리얼의 Virtual Bone 에 해당합니다). 0 이면 `_from`, 1 이면 `_to` 입니다.
     * @details `<VirtualBone>` 의 칸도 이 형식이다(읽기 스키마와 런타임 정의가 한 벌).
     */
    REFLECT()
    struct SW_API VirtualBoneDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{};
        PROPERTY( Required )
        hashed_string _from{};
        PROPERTY( Required )
        hashed_string _to{};
        PROPERTY()
        float32 _weight{ 0.5f };

        /** @brief 두 본의 유닛 공간 변환 @p from · @p to 를 `_weight` 로 섞은 이 가상 본의 변환입니다. */
        float4x4 blend( const float4x4& from, const float4x4& to ) const;
    };

    /** @brief 소켓 파일 루트(`<SocketSet>`)입니다. 가상 본과 소켓은 종류마다 되풀이하는 자식 원소다. */
    REFLECT()
    struct SW_API SocketSetRootParams
    {
        REFLECT_BODY();

        PROPERTY( RepeatedElement, Name = "VirtualBone" )
        vector<VirtualBoneDef> _listVirtualBone{};
        PROPERTY( RepeatedElement, Name = "Socket" )
        vector<SocketParams> _listSocket{};
    };

    /** @brief 소켓 에셋 하나입니다. 소켓 항목과 가상 본을 담습니다. */
    class SW_API SocketSet
    {
    public:
        /** @brief 소켓 에셋 파일의 확장자입니다(편집 창이 문서를 고르는 판정). */
        static constexpr const utf8* kExtension = ".sockets.xml";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { kExtension, AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `CharacterDataRegistration.cpp` 의 공유 캐시 줄). 타입 있는 참조 `AssetRef<SocketSet>` 가 접미사로 가른다. */
        static constexpr AssetTypeDesc kAssetType{ "SocketSet", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} };

        /**
         * @brief XML 텍스트에서 읽습니다(성공하면 내용을 통째로 바꾸고, 틀리면 부르기 전 그대로 — `StagedRead::into`). 모르는 속성이나 원소, 종류(@p types 에 없음), 겹친 이름은 오류입니다.
         * @param pBones 있으면 부모 본 이름도 대조합니다(없는 본은 오류입니다).
         */
        [[nodiscard]] bool loadFromDetachedText( string_view xmlText, string_view sourceName, const SocketTypeTable& types, const CharacterBoneArray* pBones = nullptr );
        /** @brief 에셋 파일에서 읽습니다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID, const SocketTypeTable& types, const CharacterBoneArray* pBones = nullptr );
        /** @brief XML 텍스트로 씁니다(적은 필드만 씁니다). 부모(`_base`)를 펼친 한 벌이며 부모를 적지 않습니다 — 파일 저장은 `saveToFile` 입니다. */
        string saveToString() const;
        /**
         * @brief @p absPath 에 씁니다. 부모(`_base`)를 가리키던 파일에서 읽었으면 부모와의 차이로 씁니다(`DataCatalogInheritance::makeFileDelta`, 규칙은 카탈로그 표).
         * @details 차이를 다시 읽어 같은 한 벌이 나올 때만 씁니다 — 부모가 적은 칸을 자식이 지운 것처럼 차이로 적을 수 없는 편집은 쓰지 않고 오류다(부모를 끊지 않는다).
         *          부모는 @p types 로 읽습니다. 언리얼 데이터 에셋 상속 · 유니티 프리팹 변형이 덮어쓴 값만 저장하는 것과 같은 자리다.
         */
        [[nodiscard]] bool saveToFile( const AbsolutePath& absPath, const SocketTypeTable& types ) const;
        /** @brief 읽은 파일이 가리킨 부모의 에셋 id 입니다. 부모 없이 읽었으면 비어 있습니다. */
        const string& getBaseID() const { return _baseID; }

        /** @brief 항목을 더합니다. 같은 이름이 있으면 바꿉니다. */
        void addSocket( const SocketDef& socket );
        /** @brief 가상 본을 더합니다. 같은 이름이 있으면 바꿉니다. */
        void addVirtualBone( const VirtualBoneDef& virtualBone );
        /** @brief 이름의 항목입니다. 없으면 nullptr 입니다. */
        const SocketDef* findSocket( const hashed_string& name ) const;
        /** @brief 이름의 가상 본입니다. 없으면 nullptr 입니다. */
        const VirtualBoneDef* findVirtualBone( const hashed_string& name ) const;
        /** @brief 항목들입니다. */
        const vector<SocketDef>& getSockets() const { return _listSocket; }
        /** @brief 가상 본들입니다. */
        const vector<VirtualBoneDef>& getVirtualBones() const { return _listVirtualBone; }
        /** @brief 모두 비웁니다. */
        void clear();

        /**
         * @brief 위층(@p upper)을 이름으로 덮어씁니다. 같은 이름은 위층이 적은 필드만 바꾸고, 새 이름은 추가합니다. 가상 본은 통째로 바꿉니다.
         * @details 스켈레톤 층에 메시 층, 그 위에 외형 층을 차례로 호출한다.
         */
        void applyOverride( const SocketSet& upper );
        /**
         * @brief 부모 이름(본 또는 이 에셋의 가상 본)과 가상 본의 두 본이 @p listBoneName(`CharacterBoneArray::_listName`)에 있는지 검사합니다. 없으면 문제(종류 id 와 글)를 @p pOutIssues 에 추가하고 false 를 반환합니다.
         * @details 이름만 받는다 — 본 이름 표만 든 에디터가 변환까지 든 `CharacterBoneArray` 를 검사 때마다 지어 복사하지 않게 한다.
         */
        bool validateBones( const vector<hashed_string>& listBoneName, ValidationContext* pOutIssues ) const;
        /**
         * @brief 소켓의 종류가 @p types 에 있고 대체 소켓(`_listFallback`)이 이 에셋에 있는지 검사합니다. 없으면 문제를 @p pOutIssues 에 추가하고 false 를 반환합니다.
         * @details 소켓 검사는 이 함수와 `validateBones` 두 개가 전부다 — 에디터(캐릭터 에디터 Sockets 탭)도 이것을 부른다.
         */
        bool validateReferences( const SocketTypeTable& types, ValidationContext* pOutIssues ) const;
        /**
         * @brief 항목의 유닛 공간 변환을 본 변환에서 계산합니다(부모 본, 가상 본, 루트).
         * @return 부모를 찾지 못하면 false 입니다.
         */
        bool computeSocketTransform( const SocketDef& socket, const CharacterBoneArray& bones, float4x4& outUnitTransform ) const;
        /**
         * @brief 항목의 부모(부모 본 · 가상 본, 비었으면 유닛 루트 = 단위 행렬)의 유닛 공간 변환입니다. 항목의 변환은 이 위에 얹힌다(`makeLocalTransform() × 이것`).
         * @details 에디터의 소켓 기즈모가 끈 월드 자리를 부모 기준 로컬로 되돌릴 때 쓴다 — 런타임과 같은 부모 해석이어야 저장한 값이 같은 자리에 붙는다.
         * @return 부모를 찾지 못하면 false 입니다.
         */
        [[nodiscard]] bool computeParentTransform( const SocketDef& socket, const CharacterBoneArray& bones, float4x4& outUnitTransform ) const;
        /**
         * @brief `computeParentTransform` 과 같은 해석(부모 본 → 가상 본 → 루트)을 본 조회 @p findBoneModel 로 합니다.
         * @details @p findBoneModel( 이름 ) 은 본의 유닛 공간 행렬(`optional<float4x4>`, 없으면 비어 있다)이다. 바인드 본 배열이 아닌 지금 포즈로 풀 때 쓴다(`SocketSetComponent`).
         * @return 부모를 찾지 못하면 비어 있습니다.
         */
        template <typename TFindBoneModel>
        optional<float4x4> findParentTransform( const SocketDef& socket, TFindBoneModel&& findBoneModel ) const
        {
            if ( socket._parent.empty() )
                return float4x4::Identity;
            optional<float4x4> bone = findBoneModel( socket._parent );
            if ( bone.has_value() )
                return bone;
            const VirtualBoneDef* pVirtualBone = findVirtualBone( socket._parent );
            if ( pVirtualBone == nullptr )
                return nullopt;
            const optional<float4x4> from = findBoneModel( pVirtualBone->_from );
            const optional<float4x4> to   = findBoneModel( pVirtualBone->_to );
            if ( from.has_value() == false || to.has_value() == false )
                return nullopt;
            return pVirtualBone->blend( *from, *to );
        }

    private:
        void readRoot( const XMLNode& root, const SocketTypeTable& types, CharacterDataReader& reader );
        /** @brief 글 입구와 에셋 입구가 찾은 루트를 읽습니다. 펼치기 전 글 @p text 의 `_base` 를 들고, 뼈 검사(@p pBones 가 있으면)를 읽개에 더한다. */
        void readLoaded( const XMLNode& root, string_view text, const SocketTypeTable& types, const CharacterBoneArray* pBones, CharacterDataReader& reader );
        /** @brief 읽은 소켓 줄 하나를 항목으로 더합니다. 적은 칸만 덮어쓰기 표시를 단다. */
        void addSocket( const SocketParams& params, const SocketTypeTable& types, CharacterDataReader& reader );

    private:
        vector<SocketDef>      _listSocket;
        vector<VirtualBoneDef> _listVirtualBone;
        string                 _baseID; ///< 읽은 파일의 `_base`. `saveToFile` 이 차이로 쓴다
    };

    /** @brief 소켓 에셋을 엔진 기본 소켓 종류 테이블로 읽어 나눠 줍니다("SocketSet"). 모르는 필드나 종류는 오류를 남기고 nullptr 입니다. 다시 읽으면 새 판을 넣습니다(멤버로 쥐는 쪽은 `SharedAssetRef` 로 새 판을 본다). */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_API_EXTERN_TEMPLATE, SocketSet );
} // namespace sw
