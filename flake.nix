{
  description = "basecamp-installer-common v2 — Split Qt-free basecamp_installer_core (SLH-DSA-SHA2-192s, BLAKE3-256, ICU spoof check, CborListSource) and Host-Shell basecamp_installer_qt";

  inputs = {
    logos-sdk-cpp.url = "github:logos-co/logos-sdk-cpp/25e33c3eb0cb4cb97b3d798373dee7a791fa68ff";
    logos-sdk-common.follows = "logos-sdk-cpp/logos-sdk-common";
    nixpkgs.follows = "logos-sdk-cpp/nixpkgs";
    logos-view-module = {
      url = "github:logos-co/logos-view-module/logos-core-nim";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
    };
  };

  outputs = { self, nixpkgs, logos-sdk-cpp, logos-sdk-common, logos-view-module }:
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
            inherit core qt icuStaticPic;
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
