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
              actionlint
              arduino-cli.pureGoPkg
              coreutils
              curl
              esptool
              findutils
              git
              gitleaks
              gnugrep
              go-task
              jq
              nodejs_24
              ollama
              (python3.withPackages (ps: [
                ps.markdown
                ps.mkdocs
                ps.pyyaml
              ]))
              ripgrep
              rtk
              shellcheck
              shfmt
              unzip
              usbutils
              uv

              # 公式ファーム（ESP-IDF）の再現ビルド用。
              bison
              ccache
              cmake
              dfu-util
              flex
              gperf
              libffi
              libusb1
              ninja
              openssl
              pkg-config
            ];

            shellHook = ''
              export M5STACK_DEV_SHELL=1
              echo "StackChan開発環境: task setup:stackchan / task stackchan:build / task stackchan:control"
            '';
          };
        }
      );
    };
}
