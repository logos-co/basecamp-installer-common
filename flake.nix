{
  description = "basecamp-installer-common v2 — Split Qt-free basecamp_installer_core (SLH-DSA-SHA2-192s, BLAKE3-256, ICU spoof check, CborListSource) and Host-Shell basecamp_installer_qt";

  inputs = {
    # logos-sdk-cpp: generated clients carry their contract root and schema response
    # (`route_request()`, master 30b904e), request keys are 128 random bits (G339), and each client
    # carries its methods' and events' declaration roots for a route's `access` (master 90b53b9), and
    # the route lease (`RouteLease`; logos-sdk-common docs/ROUTE-LEASE.md), whose renewal keeps the
    # handle since master 87aeb0b.
    # logos-sdk-common is the one it pins.
    logos-sdk-cpp.url = "github:logos-co/logos-sdk-cpp/2d1eb1b5a0df1290ebb4b924bd6d7fa43adf5928";
    logos-sdk-common.follows = "logos-sdk-cpp/logos-sdk-common";
    nixpkgs.follows = "logos-sdk-cpp/nixpkgs";
    # The Package Manager's contract (spec App A) and its supporting manifest types, as core mirrors
    # them; only the mirror files are read. The apps pin the same core revision.
    logos-core-nim = {
      url = "github:logos-co/logos-core-nim/4143bb915e04681dd69cf81dd92decb85e589928";
      flake = false;
    };
    logos-view-module = {
      url = "github:logos-co/logos-view-module/logos-core-nim";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
    };
    # intents_module's contract and configuration, from its own repository (dlipicar fork,
    # logos-core-nim branch).
    intents-module = {
      url = "github:dlipicar/logos-intents-module/825db9e6285c1fe32d212884fbea582bec635194";
      flake = false;
    };
  };

  outputs = { self, nixpkgs, logos-sdk-cpp, logos-sdk-common, logos-core-nim, logos-view-module, intents-module }:
    let
      inherit (nixpkgs) lib;
      systems = [ "aarch64-darwin" "x86_64-linux" "aarch64-linux" ];

      perSystem = system:
        let
          pkgs = nixpkgs.legacyPackages.${system};
          isDarwin = pkgs.stdenv.hostPlatform.isDarwin;
          stdenv = if isDarwin then pkgs.llvmPackages_21.stdenv else pkgs.gcc15Stdenv;
          logosSdkCpp = logos-sdk-cpp.packages.${system}.logos-sdk-cpp;
          logosViewModule = logos-view-module.packages.${system}.logos-view-module;
          lcnCommon = logos-sdk-common.packages.${system}.lcn-common;

          # The clients this library reads and requests through, generated from each provider's
          # contract as the provider describes it. Each `<Name>Client::route_request()` carries the
          # contract's root and `logos.schema_response`; nothing here types a root.
          #   - `logos_package_manager`: a system contract (core's PKG App A mirror, with the manifest
          #     types and CFG §9 as supporting documents, as core's own kit is generated).
          #   - `lcn.storage_fetch`: the interface every fetch provider implements (logos-sdk-common).
          #   - `intents_module`: its contract and configuration from its own repository (the
          #     `intents-module` input), as intents_module's flake describes them.
          clientHeaders = pkgs.runCommand "basecamp-installer-client-headers"
            { nativeBuildInputs = [ lcnCommon logosSdkCpp ]; }
            ''
              set -euo pipefail
              mkdir -p $out

              lcn-common describe --system --out:$out \
                --supporting:${logos-core-nim}/spec/mirrors/PKG/4.manifest.cddl \
                --supporting:${logos-sdk-common}/spec/mirrors/CFG/9.configuration-types.cddl \
                ${logos-core-nim}/spec/mirrors/PKG/app-a.contract.cddl
              logos-cpp-gen render $out/logos_package_manager.lcnbd --out:$out
              logos-cpp-gen client $out/logos_package_manager.lcnbd --out:$out

              lcn-common describe --out:$out ${logos-sdk-common}/logos_sdk_common/contracts/lcn_storage_fetch.cddl
              logos-cpp-gen render $out/lcn_NS_storage_fetch.lcnbd --out:$out
              logos-cpp-gen client $out/lcn_NS_storage_fetch.lcnbd --out:$out

              lcn-common describe --out:$out \
                --configuration:${intents-module}/contracts/intents_config.cddl \
                --configuration-root:intents_config.config \
                ${intents-module}/contracts/intents_module.cddl
              logos-cpp-gen render $out/intents_module.lcnbd --out:$out
              logos-cpp-gen client $out/intents_module.lcnbd --out:$out

              test -s $out/logos_package_manager_client.hpp
              test -s $out/lcn_NS_storage_fetch_client.hpp
              test -s $out/intents_module_client.hpp
            '';

          # Static-PIC ICU built with the exact same stdenv so sandboxed `.lgx` backends
          # (`package_manager_ui_backend`, `app_manager_ui_backend`) link ICU statically with
          # ZERO dynamic ICU or `libstdc++.so.6` deps and pass `logos-module-check --placement direct`.
          icuStaticPic = stdenv.mkDerivation {
            pname = "icu-static-pic";
            version = pkgs.icu.version;
            src = pkgs.icu.src;
            sourceRoot = "icu/source";
            nativeBuildInputs = [ pkgs.python3 ];
            configureFlags = [
              "--enable-static"
              "--disable-shared"
              "--disable-tests"
              "--disable-samples"
              "--disable-extras"
              "--disable-layoutex"
              "--disable-io"
              "--with-data-packaging=static"
            ];
            # Without ICU_NO_USER_DATA_OVERRIDE a table in the folder that ICU_DATA names would come before these.
            CFLAGS = "-fPIC -O2 -fvisibility=hidden -DICU_NO_USER_DATA_OVERRIDE";
            CXXFLAGS = "-fPIC -O2 -fvisibility=hidden -DICU_NO_USER_DATA_OVERRIDE" + lib.optionalString (!isDarwin) " -fno-gnu-unique";
            dontDisableStatic = true;
            enableParallelBuilding = true;
            postInstall = "install -Dm644 stubdata/libicudata.a $out/stand-in/libicudata.a";
          };

          # For the tests: a table without entries for names, where ICU would look for it below the folder of ICU_DATA.
          plantedTable = pkgs.runCommand "icu-planted-table" { } ''
            mkdir -p $out/icudt${lib.versions.major pkgs.icu.version}l
            printf '0061 ;\t0061 ;\tMA\n' > confusables.txt
            ${lib.getDev pkgs.icu}/bin/gencfu -r confusables.txt -o $out/icudt${lib.versions.major pkgs.icu.version}l/confusables.cfu
          '';
          # What a folder that the environment names may not change.
          checkPlantedTable = ''
            ./tst_installer_core --planted-table-counts ${plantedTable}
            ICU_DATA=${plantedTable} ./tst_installer_core
            ICU_DATA=${plantedTable} ./tst_installer_core --look-alike-tables | diff ../look-alike-tables.txt -
          '';

          # The same for x86_64 Windows with the compiler of `windowsPkgs`, for the library `windowsFor` makes. Its data is
          # the two tables that Trust.cpp opens, 0.1 MB instead of 32: each program and module there carries its own copy.
          # `u_charType`, `u_isalnum` and `u_strFoldCase` read tables that are compiled into the code.
          icuStaticWindows =
            windowsPkgs:
            windowsPkgs.stdenv.mkDerivation {
              pname = "icu-static-windows";
              inherit (icuStaticPic) version src sourceRoot;
              nativeBuildInputs = [ pkgs.python3 ];
              postPatch = ''
                icupkg=${lib.getDev pkgs.icu}/bin/icupkg
                all=$(echo data/in/icudt*l.dat)
                printf 'confusables.cfu\nnfkc.nrm\n' > tables.txt
                mkdir tables cut
                $icupkg -x tables.txt -d tables "$all"
                # icupkg takes the prefix of the tables' names from the name of the file.
                $icupkg -s tables -a tables.txt new "cut/$(basename "$all")"
                $icupkg -l "cut/$(basename "$all")" | cmp - tables.txt
                mv "cut/$(basename "$all")" "$all"
                # What ICU asks of everything that includes it when it is linked statically.
                sed -i '1i #ifndef U_STATIC_IMPLEMENTATION\n#define U_STATIC_IMPLEMENTATION\n#endif' common/unicode/platform.h
              '';
              configureFlags = icuStaticPic.configureFlags ++ [
                "--disable-tools"
                "--with-cross-build=${pkgs.icu.buildRootOnly}"
              ];
              CFLAGS = "-O2 -DICU_NO_USER_DATA_OVERRIDE";
              CXXFLAGS = "-O2 -DICU_NO_USER_DATA_OVERRIDE";
              dontDisableStatic = true;
              enableParallelBuilding = true;
              preInstall = "mkdir -p $out/bin";   # its installer puts the data library there
              # The names it has on the other systems. ICU's libsicudt.a is a stand-in without the tables.
              postInstall = ''
                install -Dm644 $out/lib/libsicudt.a $out/stand-in/libicudata.a
                mv $out/lib/libsicuin.a $out/lib/libicui18n.a
                mv $out/lib/libsicuuc.a $out/lib/libicuuc.a
                mv -f $out/bin/sicudt.a $out/lib/libsicudt.a
                mv $out/lib/libsicudt.a $out/lib/libicudata.a
                [ "$(stat -c %s $out/lib/libicudata.a)" -gt 100000 ] || { echo "the tables are not in libicudata.a" >&2; exit 1; }
              '';
            };

          srcFiltered = lib.fileset.toSource {
            root = ./.;
            fileset = lib.fileset.unions [
              ./CMakeLists.txt
              ./LICENSE-APACHE-v2
              ./LICENSE-MIT
              ./cmake
              ./include
              ./qml
              ./src
              ./tests/cpp
              ./third_party
            ];
          };

          # 1. Qt-free `basecamp_installer_core` (dynamic ICU, zero Qt)
          core = stdenv.mkDerivation {
            pname = "basecamp-installer-core";
            version = "2.0.0";
            src = srcFiltered;
            nativeBuildInputs = [ pkgs.cmake pkgs.ninja pkgs.pkg-config logosSdkCpp logosViewModule ]
              ++ (if isDarwin then [ pkgs.darwin.cctools ] else [ pkgs.binutils ]);
            buildInputs = [ pkgs.icu ];
            cmakeFlags = [
              "-DCMAKE_PREFIX_PATH=${logosSdkCpp};${logosViewModule}"
              "-DBASECAMP_INSTALLER_BUILD_QT=OFF"
              "-DBASECAMP_INSTALLER_BUILD_TESTS=ON"
              "-DBASECAMP_INSTALLER_CLIENTS_DIR=${clientHeaders}"
            ];
            doCheck = true;
            checkPhase = ''
              runHook preCheck
              ctest --output-on-failure
              ./tst_installer_core --look-alike-tables | tee ../look-alike-tables.txt
              ${checkPlantedTable}
              # Verify ZERO Qt dynamic library linkage on tst_installer_core
              ${if isDarwin then ''
                if otool -L ./tst_installer_core | grep -qiE 'Qt|qt6'; then
                  echo "FAIL: basecamp_installer_core linked Qt!" >&2
                  otool -L ./tst_installer_core >&2
                  exit 1
                fi
              '' else ''
                if readelf -dW ./tst_installer_core | grep -qiE 'Qt|qt6'; then
                  echo "FAIL: basecamp_installer_core linked Qt!" >&2
                  readelf -dW ./tst_installer_core >&2
                  exit 1
                fi
              ''}
              runHook postCheck
            '';
            postInstall = "cp ../look-alike-tables.txt $out/";
          };

          # 2. Qt-free `basecamp_installer_core` with static-PIC ICU (for sandboxed .lgx backends)
          coreStaticIcu = stdenv.mkDerivation {
            pname = "basecamp-installer-core-static-icu";
            version = "2.0.0";
            src = srcFiltered;
            nativeBuildInputs = [ pkgs.cmake pkgs.ninja logosSdkCpp logosViewModule ]
              ++ (if isDarwin then [ pkgs.darwin.cctools ] else [ pkgs.binutils ]);
            cmakeFlags = [
              "-DCMAKE_PREFIX_PATH=${logosSdkCpp};${logosViewModule}"
              "-DBASECAMP_ICU_STATIC_DIR=${icuStaticPic}"
              "-DBASECAMP_INSTALLER_BUILD_QT=OFF"
              "-DBASECAMP_INSTALLER_BUILD_TESTS=ON"
              "-DBASECAMP_INSTALLER_CLIENTS_DIR=${clientHeaders}"
            ];
            doCheck = true;
            checkPhase = ''
              runHook preCheck
              ctest --output-on-failure
              ./tst_installer_core --look-alike-tables | tee ../look-alike-tables.txt | diff ${core}/look-alike-tables.txt -
              ${checkPlantedTable}
              ${if isDarwin then ''
                if otool -L ./tst_installer_core | grep -qiE 'Qt|qt6|libicu'; then
                  echo "FAIL: coreStaticIcu linked Qt or dynamic ICU!" >&2
                  otool -L ./tst_installer_core >&2
                  exit 1
                fi
              '' else ''
                if readelf -dW ./tst_installer_core | grep -qiE 'Qt|qt6|libicu'; then
                  echo "FAIL: coreStaticIcu linked Qt or dynamic ICU!" >&2
                  readelf -dW ./tst_installer_core >&2
                  exit 1
                fi
              ''}
              runHook postCheck
            '';
            passthru = {
              inherit icuStaticPic;
            };
          };

          # 2b. The same library for x86_64 Windows, and its tests, built on x86_64 Linux with the compiler of `windowsPkgs`:
          #     the package that it goes into gives its own set. The tests run on a Windows machine
          #     (tests/windows/run-tests.ps1), where the look-alike tables have to say what they say here.
          windowsFor =
            { windowsPkgs }:
            let
              icu = icuStaticWindows windowsPkgs;
              built =
                tests:
                windowsPkgs.stdenv.mkDerivation {
                  pname = "basecamp-installer-core-static-icu-windows" + lib.optionalString tests "-tests";
                  version = "2.0.0";
                  src = srcFiltered;
                  nativeBuildInputs = [ pkgs.cmake pkgs.ninja ];
                  cmakeFlags = [
                    "-DCMAKE_PREFIX_PATH=${logosSdkCpp};${logosViewModule}"
                    "-DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=BOTH"
                    "-DBASECAMP_ICU_STATIC_DIR=${icu}"
                    "-DBASECAMP_INSTALLER_BUILD_QT=OFF"
                    "-DBASECAMP_INSTALLER_BUILD_TESTS=${if tests then "ON" else "OFF"}"
                    "-DBASECAMP_INSTALLER_CLIENTS_DIR=${clientHeaders}"
                    "-DCMAKE_EXE_LINKER_FLAGS=-static"
                  ];
                  dontUseCmakeInstall = tests;
                  dontUseNinjaInstall = tests;
                  ${if tests then "installPhase" else null} = ''
                    mkdir -p $out
                    cp -r ${plantedTable} $out/planted
                    cp tst_installer_core.exe tst_no_tables.exe tst_route_lease.exe ${core}/look-alike-tables.txt ${./tests/windows/run-tests.ps1} $out/
                    mv $out/*-run-tests.ps1 $out/run-tests.ps1
                  '';
                  passthru.icuStaticPic = icu;
                };
            in
            {
              core-static-icu = built false;
              tests = built true;
            };
          onWindows = windowsFor { windowsPkgs = pkgs.pkgsCross.ucrt64; };
          buildsForWindows = system == "x86_64-linux";

          # 3. Host-Shell Qt6/QML layer (`basecamp_installer_core` + `basecamp_installer_qt` + qml/Installer)
          qt = stdenv.mkDerivation {
            pname = "basecamp-installer-qt";
            version = "2.0.0";
            src = srcFiltered;
            nativeBuildInputs = [ pkgs.cmake pkgs.ninja pkgs.pkg-config logosSdkCpp logosViewModule ];
            buildInputs = [ pkgs.icu pkgs.qt6.qtbase pkgs.qt6.qtdeclarative ];
            dontWrapQtApps = true;
            cmakeFlags = [
              "-DCMAKE_PREFIX_PATH=${logosSdkCpp};${logosViewModule}"
              "-DBASECAMP_INSTALLER_BUILD_QT=ON"
              "-DBASECAMP_INSTALLER_BUILD_TESTS=ON"
              "-DBASECAMP_INSTALLER_CLIENTS_DIR=${clientHeaders}"
            ];
            doCheck = true;
            QT_QPA_PLATFORM = "offscreen";
            checkPhase = ''
              runHook preCheck
              ctest --output-on-failure
              runHook postCheck
            '';
          };
        in
        {
          packages = {
            inherit core qt icuStaticPic clientHeaders;
            core-static-icu = coreStaticIcu;
            default = qt;
          }
          // lib.optionalAttrs buildsForWindows {
            core-static-icu-windows = onWindows.core-static-icu;
            core-tests-windows = onWindows.tests;
          };
          lib = lib.optionalAttrs buildsForWindows { inherit windowsFor; };
          checks = {
            core-tests = core;
            core-static-icu-tests = coreStaticIcu;
            qt-tests = qt;
            default = pkgs.runCommand "basecamp-installer-common-all-checks" { } ''
              mkdir -p $out
              test -f "${core}/lib/libbasecamp_installer_core.a"
              test -f "${coreStaticIcu}/lib/libbasecamp_installer_core.a"
              test -f "${qt}/lib/libbasecamp_installer_qt.a"
              echo "PASSED basecamp-installer-common v2 (core + core-static-icu + qt)" > $out/report.txt
            '';
          };
          devShells.default = pkgs.mkShell {
            nativeBuildInputs = [ pkgs.cmake pkgs.ninja pkgs.pkg-config logosSdkCpp logosViewModule ];
            buildInputs = [ pkgs.icu pkgs.qt6.qtbase pkgs.qt6.qtdeclarative ];
          };
        };

      bySystem = lib.genAttrs systems perSystem;
    in
    {
      lib = lib.genAttrs systems (s: bySystem.${s}.lib);
      packages = lib.genAttrs systems (s: bySystem.${s}.packages);
      checks = lib.genAttrs systems (s: bySystem.${s}.checks);
      devShells = lib.genAttrs systems (s: bySystem.${s}.devShells);
    };
}
