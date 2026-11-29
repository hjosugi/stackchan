{
  description = "StackChan向けの再現可能で安全な開発環境";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";

  outputs =
    { nixpkgs, ... }:
    let
      supportedSystems = [
        "x86_64-linux"
        "aarch64-linux"
      ];
      forAllSystems = nixpkgs.lib.genAttrs supportedSystems;
    in
    {
      devShells = forAllSystems (
        system:
        let
          pkgs = import nixpkgs { inherit system; };
        in
        {
          default = pkgs.mkShell {
            packages = with pkgs; [
              acl
              arduino-cli.pureGoPkg
              coreutils
              esptool
              git
              gitleaks
              go-task
              nodejs_24
              (python3.withPackages (ps: [ ps.markdown ]))
              ripgrep
              rtk
              shellcheck
              shfmt
              usbutils
            ];

            shellHook = ''
              export M5STACK_DEV_SHELL=1
              echo "M5Stack開発環境: task device:detect / task arduino:setup / task stackchan:build"
            '';
          };
        }
      );
    };
}
