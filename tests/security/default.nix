{ inputs ? (builtins.getFlake "git+file://${toString ../..}").inputs
, system ? builtins.currentSystem
}:
let
  pkgs = import inputs.nixpkgs { inherit system; };
  programs = import ../../nix/package.nix { inherit pkgs inputs; };
  contract = (inputs.btrc.lib.buildPackage pkgs) {
    name = "drive-security-contract";
    src = (import ../lib/test-source.nix { inherit pkgs inputs; }) {
      root = ../..;
      fileset = pkgs.lib.fileset.unions [
        ./Main.btrc
        ../../src/btrc.toml
        ../../src/door/Channel.btrc
        ../../src/door/Channel.h
        ../../src/status/Held.btrc
        ../../src/status/Progress.btrc
        (pkgs.lib.fileset.fileFilter (file: file.hasExt "btrc" || file.hasExt "h") ../../src/auth)
        (pkgs.lib.fileset.fileFilter (file: file.hasExt "btrc" || file.hasExt "h") ../../src/engine)
        (pkgs.lib.fileset.fileFilter (file: file.hasExt "btrc" || file.hasExt "h") ../../src/remote)
        (pkgs.lib.fileset.fileFilter (file: file.hasExt "btrc" || file.hasExt "h") ../../src/store)
      ];
    };
    programs.drive-security-contract = "tests/security/Main.btrc";
  };
in pkgs.runCommand "drive-security" { nativeBuildInputs = [ pkgs.curl ]; } ''
  ${programs.fake}/bin/drive-fake 18479 > fake.log &
  fake=$!
  for attempt in $(seq 50); do grep -q READY fake.log && break; sleep 0.1; done
  mkdir scratch
  ${contract}/bin/drive-security-contract 18479 "$PWD/scratch" || { kill $fake; exit 1; }
  kill $fake
  touch $out
''
