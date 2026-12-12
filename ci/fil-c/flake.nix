{
  description = "Fil-C build environment for INN";

  inputs.filnix.url = "github:mbrock/filnix";

  outputs = { filnix, ... }:
    let
      fil = filnix.legacyPackages.x86_64-linux.pkgsFilc;
    in
    {
      packages.x86_64-linux = {
        inherit (fil) db cyrus_sasl;
        toolchain = filnix.packages.x86_64-linux.filcc;
      };
      devShells.x86_64-linux.default = fil.mkShell {
        nativeBuildInputs = with fil.buildPackages; [ pkg-config ];
        buildInputs = with fil; [
          sqlite zlib openssl krb5 pam libxcrypt
          db cyrus_sasl perl python312
        ];
        PERL = "${fil.perl}/bin/perl";
        PYTHON = "${fil.python312}/bin/python3";
        SASLPASSWD2 = "${fil.lib.getBin fil.cyrus_sasl}/bin/saslpasswd2";
        PATH_KRB5_CONFIG = "${fil.lib.getDev fil.krb5}/bin/krb5-config";
      };
    };
}
