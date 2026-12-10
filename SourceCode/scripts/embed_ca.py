from pathlib import Path
import ssl

Import("env")

root = Path(env.subst("$PROJECT_DIR"))
generated = Path(env.subst("$BUILD_DIR")) / "generated"
certificate = (root / "certs" / "broker-ca.pem").read_text(encoding="ascii").strip()
ssl.PEM_cert_to_DER_cert(certificate)
generated.mkdir(parents=True, exist_ok=True)
header = generated / "BrokerCa.h"
source = '#pragma once\n\nconstexpr char MQTT_CA_PEM[] = R"PEM(\n' + certificate + '\n)PEM";\n'
if not header.exists() or header.read_text(encoding="ascii") != source:
    header.write_text(source, encoding="ascii")
env.Append(CPPPATH=[str(generated)])
