{ inputs ? (builtins.getFlake "git+file://${toString ../..}").inputs
, system ? builtins.currentSystem
}:
let
  pkgs = import inputs.nixpkgs { inherit system; };
  qa = (inputs.btrc.lib.buildPackage pkgs) {
    name = "drive-qa-suite";
    linkPlan = true;
    buildInputs = [ pkgs.gtk4 pkgs.wayland pkgs.libx11 ];
    wrapperArgs = [ "--prefix" "LD_LIBRARY_PATH" ":" "${pkgs.vulkan-loader}/lib" ];
    src = (import ../lib/test-source.nix { inherit pkgs inputs; }) {
      root = ../..;
      fileset = pkgs.lib.fileset.unions [
        ./Main.btrc
        ../../src/ask/AskDialog.btrc
        (pkgs.lib.fileset.fileFilter (file: file.hasExt "btrc") ../../src/status)
        (pkgs.lib.fileset.fileFilter (file: file.hasExt "btrc") ../../src/ui)
      ];
    };
    programs.drive-qa-suite = "tests/qa/Main.btrc";
  };
in qa
