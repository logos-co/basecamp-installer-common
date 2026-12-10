{
  description = "basecamp-installer-common v2 — Split Qt-free basecamp_installer_core (SLH-DSA-SHA2-192s, BLAKE3-256, ICU spoof check, CborListSource) and Host-Shell basecamp_installer_qt";

  inputs = {
    # logos-sdk-cpp: generated clients carry their contract root and schema response
    # (`route_request()`, master 30b904e), request keys are 128 random bits (G339), and each client
    # carries its methods' and events' declaration roots for a route's `access` (step12/access-roots).
    # LOCAL PIN: a clone of sdk-route-lease's step12/access-roots, until it merges into master; then
    # this becomes the master revision on GitHub. logos-sdk-common is the one it pins (v0.1.11).
    logos-sdk-cpp.url = "git+file:///Volumes/lcn-apfs/bc-apps/sdk-cpp-roots?ref=step12/access-roots&rev=af8508caa8660205b712a95864ed54c3b17b1dbd";
    logos-sdk-common.follows = "logos-sdk-cpp/logos-sdk-common";
    nixpkgs.follows = "logos-sdk-cpp/nixpkgs";
    # The Package Manager's contract (spec App A) and its supporting manifest types, as core mirrors
    # them; only the mirror files are read. The apps pin the same core revision.
    logos-core-nim = {
      url = "github:logos-co/logos-core-nim/d8f754ccd553f42e6cd0d87668da932daf3e7cbb";
      flake = false;
    };
    logos-view-module = {
      url = "github:logos-co/logos-view-module/logos-core-nim";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
    };
    # intents_module's contract and configuration, from its own repository (basecamp-fixes,
    # bc-fixes/presenter-settings). LOCAL PIN: re-pin when it is pushed, and when G1039 moves it.
    intents-module = {
      url = "git+file:///Volumes/lcn-apfs/bc-fixes/intents-module?ref=bc-fixes/presenter-settings&rev=ea836d0171d58e58b6b9075b13db9359b477c5f5";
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
            CFLAGS = "-fPIC -O2 -fvisibility=hidden";
            CXXFLAGS = "-fPIC -O2 -fvisibility=hidden" + lib.optionalString (!isDarwin) " -fno-gnu-unique";
            dontDisableStatic = true;
            enableParallelBuilding = true;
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
          };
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
      packages = lib.genAttrs systems (s: bySystem.${s}.packages);
      checks = lib.genAttrs systems (s: bySystem.${s}.checks);
      devShells = lib.genAttrs systems (s: bySystem.${s}.devShells);
    };
}
