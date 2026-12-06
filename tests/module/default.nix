{ inputs ? (builtins.getFlake "git+file://${toString ../..}").inputs
, system ? builtins.currentSystem
}:
let
  pkgs = import inputs.nixpkgs { inherit system; };
  home = "/fixture/user";
  programs = import ../../nix/package.nix { inherit pkgs inputs; };
  # The production module, evaluated for one user and pointed at the fake Drive. The units it
  # generates are what the VM boots with.
  profile = (inputs.nixpkgs.lib.nixosSystem {
    inherit system;
    modules = [
      (import ../../nix/module.nix { inherit inputs; })
      {
        services.drive = {
          enable = true;
          user = "fixture";
          api = "http://127.0.0.1:18475";
          pinned = [ "Pinned" ];
          followSeconds = 1;
          quietSeconds = 1;
          readers.deny = [ "never-reads" ];
          tray = true;
          freeFloorBytes = 0; # the test disk is small; with the default floor everything not pinned would be given back
        };
        networking.hostName = "module-test";
        users.users.fixture = { isNormalUser = true; inherit home; group = "users"; };
        boot.loader.grub.enable = false;
        fileSystems."/" = { device = "none"; fsType = "tmpfs"; };
        system.stateVersion = "24.11";
      }
    ];
  }).config;
  unit = name: "${profile.systemd.units.${name}.unit}/${name}";
  tray = profile.systemd.user.services.drive-tray;
  # Loads kf6/kfileitemaction plugins the same way Dolphin's KFileItemActions does, so the VM proves
  # the installed plugin is discovered by KIO, hides outside the mount, and runs `drive pin`/`unpin`.
  menuCheckSrc = pkgs.writeText "dolphin-menu-check.cpp" ''
    #include <KAbstractFileItemActionPlugin>
    #include <KFileItem>
    #include <KFileItemListProperties>
    #include <KPluginFactory>
    #include <KPluginMetaData>
    #include <QAction>
    #include <QApplication>
    #include <QMimeDatabase>
    #include <QUrl>
    #include <algorithm>
    #include <cstdio>

    int main(int argc, char **argv)
    {
        qputenv("QT_QPA_PLATFORM", "offscreen");
        QApplication app(argc, argv);
        if (argc < 3) { return 2; }
        const QString mode = QString::fromLocal8Bit(argv[1]);
        const QString target = mode == QStringLiteral("--trigger") && argc >= 4
            ? QString::fromLocal8Bit(argv[3]) : QString::fromLocal8Bit(argv[2]);
        const QString wanted = mode == QStringLiteral("--trigger") && argc >= 4
            ? QString::fromLocal8Bit(argv[2]) : QString();

        KFileItem item(QUrl::fromLocalFile(target));
        item.determineMimeType();
        KFileItemList items;
        items.append(item);
        KFileItemListProperties props(items);
        QString commonMime = props.mimeType();
        if (commonMime.isEmpty() && props.isFile()) { commonMime = QStringLiteral("application/octet-stream"); }

        const QMimeDatabase db;
        const auto mime = db.mimeTypeForName(commonMime);
        const auto plugins = KPluginMetaData::findPlugins(QStringLiteral("kf6/kfileitemaction"), [&mime](const KPluginMetaData &meta) {
            const QStringList list = meta.mimeTypes();
            return std::any_of(list.cbegin(), list.cend(), [&mime](const QString &supported) {
                return mime.inherits(supported);
            });
        });

        bool triggered = false;
        for (const auto &meta : plugins) {
            if (meta.pluginId() != QStringLiteral("drive-pin")) { continue; }
            auto loaded = KPluginFactory::instantiatePlugin<KAbstractFileItemActionPlugin>(meta, &app);
            if (!loaded) {
                std::fprintf(stderr, "failed to load drive-pin: %s\n", qPrintable(loaded.errorText));
                return 3;
            }
            const auto actions = loaded.plugin->actions(props, nullptr);
            for (QAction *action : actions) {
                if (mode == QStringLiteral("--list")) {
                    std::printf("%s\n", qPrintable(action->text()));
                } else if (mode == QStringLiteral("--trigger") && action->text() == wanted) {
                    action->trigger();
                    triggered = true;
                }
            }
        }
        return (mode == QStringLiteral("--trigger") && !triggered) ? 4 : 0;
    }
  '';
  menuCheck = pkgs.stdenv.mkDerivation {
    name = "dolphin-menu-check";
    dontUnpack = true;
    nativeBuildInputs = [ pkgs.cmake pkgs.ninja pkgs.kdePackages.extra-cmake-modules ];
    buildInputs = [ pkgs.kdePackages.qtbase pkgs.kdePackages.kcoreaddons pkgs.kdePackages.kio ];
    dontWrapQtApps = true;
    configurePhase = ''
      cp ${menuCheckSrc} dolphin-menu-check.cpp
      cat > CMakeLists.txt <<'EOF'
      cmake_minimum_required(VERSION 3.20)
      project(dolphin-menu-check LANGUAGES CXX)
      set(CMAKE_CXX_STANDARD 20)
      find_package(ECM REQUIRED NO_MODULE)
      set(CMAKE_MODULE_PATH ''${ECM_MODULE_PATH})
      find_package(Qt6 REQUIRED COMPONENTS Core Widgets)
      find_package(KF6 REQUIRED COMPONENTS CoreAddons KIO)
      add_executable(dolphin-menu-check dolphin-menu-check.cpp)
      target_link_libraries(dolphin-menu-check PRIVATE Qt6::Widgets KF6::CoreAddons KF6::KIOWidgets)
      install(TARGETS dolphin-menu-check RUNTIME DESTINATION bin)
      EOF
      cmake -B build -G Ninja -DCMAKE_INSTALL_PREFIX=$out
    '';
    buildPhase = "cmake --build build";
    installPhase = "cmake --install build";
  };
in assert tray.wantedBy == [ "graphical-session.target" ] && pkgs.lib.hasSuffix "/bin/drive-tray" tray.serviceConfig.ExecStart
  && tray.environment.DRIVE_RUNTIME == "/run/drive" && tray.environment.DRIVE_MOUNT == "${home}/Drive"
  && profile.services.drive.statePaths == [ "/var/lib/drive" "${home}/.config/drive" ]
  && builtins.any (p: (p.name or "") == "drive-dolphin-menu") profile.environment.systemPackages
  && builtins.elem "/lib/qt-6/plugins" profile.environment.pathsToLink
  && !profile.systemd.services.drive-door.restartIfChanged && profile.systemd.services.drive-engine.restartIfChanged
  && !profile.systemd.services.drive-engine.stopIfChanged
  && !(pkgs.lib.hasInfix "network-online.target" profile.systemd.units."drive-engine.service".text)  # the boot does not wait for the network on the engine's account
  && pkgs.lib.all (name: !(pkgs.lib.hasInfix "network-online.target" profile.systemd.units.${name}.text)) (pkgs.lib.filter (pkgs.lib.hasPrefix "drive-") (builtins.attrNames profile.systemd.units))
  && pkgs.lib.hasInfix "X-RestartIfChanged=false" profile.systemd.units."drive-door.service".text;  # a switch leaves the mount up and restarts the engine behind it  # the tray's icon starts with the desktop session and is told where the engine is
(import ../lib/vm-test.nix { inherit pkgs inputs; }) {
  name = "drive-module";
  nodes.machine = { ... }: {
    boot.kernelModules = [ "fuse" ];
    networking.hostName = "module-test";
    users.users.fixture = { isNormalUser = true; inherit home; uid = 1000; group = "users"; };
    systemd.tmpfiles.rules = [ "d /fixture 0755 root root -" ] ++ builtins.filter (pkgs.lib.hasInfix "/var/lib/drive") profile.systemd.tmpfiles.rules;
    environment.systemPackages = [ programs.drive programs.dolphinMenu programs.fake menuCheck pkgs.curl pkgs.attr pkgs.python3 pkgs.libcap ];
    environment.pathsToLink = [ "/lib/qt-6/plugins" ];
    environment.sessionVariables = { inherit (profile.environment.sessionVariables) DRIVE_RUNTIME DRIVE_MOUNT; QT_PLUGIN_PATH = "/run/current-system/sw/lib/qt-6/plugins"; };
    systemd.packages = [ (pkgs.runCommand "drive-module-units" {} ''
      mkdir -p $out/lib/systemd/system
      cp ${unit "drive-door.service"} ${unit "drive-engine.service"} $out/lib/systemd/system/
    '') ];
    systemd.targets.multi-user.wants = [ "drive-door.service" "drive-engine.service" ];
    virtualisation.memorySize = 2048;
  };
  scenario = ./Main.btrc;
  extraFiles = [ ../Fixture.btrc ];
}
