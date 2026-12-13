gcc test_tcp_tls_client.c -I/opt/homebrew/opt/openssl/include -L/opt/homebrew/opt/openssl/lib -lssl -lcrypto -o tls_client
gcc test_tcp_tls_server.c -I/opt/homebrew/opt/openssl/include -L/opt/homebrew/opt/openssl/lib -lssl -lcrypto -o tls_server
