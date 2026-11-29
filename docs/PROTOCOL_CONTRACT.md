# PROTOKOL UGOVOR — Replication IKP Tim 17

Status: nacrt pred zamrzavanje  
Članovi: A i B  
Protokol: verzija 1

## 1. TCP okvir

Svaki frame ima 6-bajtno zaglavlje i opcionalno telo:

| Polje | Veličina | Kodiranje |
|---|---:|---|
| Verzija | 1 B | bez potpisivanja |
| Tip | 1 B | numerička vrednost `MessageType` |
| Dužina tela | 4 B | big-endian |

Ukupna veličina zaglavlja je 6 B. Višebajtne vrednosti u telima i zaglavlju prenose se big-endian. `float32` se prenosi kao IEEE 754 bitovi, bez zaokruživanja.

Maksimalna dužina tela je 1 MiB (`1048576` B). Okvir čija dužina tela premašuje maksimum odbija se pre čitanja tela. Nepotpun zaglavlje ili telo prekida prijem i smatra se greškom veze.

## 2. Tipovi poruka

| Tip | Numerička vrednost | Smer | Kada se šalje |
|---|---:|---|---|
| CONNECT | 1 | Uređaj/ClientLib -> OriginalMaster | Zahtev za povezivanje na ime reda |
| CONNECT_REPLY | 2 | OriginalMaster -> ClientLib | Master je pripremio Original-QueueProc i vraća port |
| BUSY | 3 | Čeka odluku A i B: Original-QueueProc ili OriginalMaster -> ClientLib | Red još nije spreman za uređaje tokom integrity update-a |
| PAIR_HELLO | 4 | Original-QueueProc -> KopijaMaster | Uparivanje procesa istog reda |
| PAIR_HELLO_REPLY | 5 | KopijaMaster -> Original-QueueProc | KopijaMaster je dobio spreman port Kopija-QueueProc |
| DEVICE_DATA | 6 | Uređaj/ClientLib -> Original-QueueProc | Merenje pre početne dodele `messageId` |
| DATA | 7 | Original-QueueProc -> Kopija-QueueProc | Prenos potvrđive poruke na Kopiju |
| ACK | 8 | Kopija-QueueProc -> Original-QueueProc | Trajno sačuvan ili ranije trajno sačuvan duplikat |
| GET_MESSAGES | 9 | Original-QueueProc -> Kopija-QueueProc | Integrity update pri startu Original procesa |
| RESPONSE | 10 | Kopija-QueueProc -> Original-QueueProc | Jedan paket poruka iz integrity update-a |
| ERROR_MSG | 11 | Prijemnik -> pošiljalac | Pri protokolnoj ili operativnoj grešci |

## 3. Telo poruka

### DATA

| Polje | Tip | Veličina | Jedinica |
|---|---|---:|---|
| `messageId` | `uint64` | 8 B | --- |
| `deviceNumber` | `uint32` | 4 B | --- |
| `current` | `float32` | 4 B | A |
| `voltage` | `float32` | 4 B | V |
| `power` | `float32` | 4 B | W |

Ukupno: 24 B.

### Ostale poruke

| Tip | Predloženi format | Status |
|---|---|---|
| ACK | `messageId uint64` (8 B) | Fiksno iz `AckBody` |
| CONNECT | `QueueNameBody`: tačno 128 B, ime reda kao bajtovi, nule dopunjavanje, završna nula obavezna; praktični sadržaj bez nula je do 127 B | Trenutna vrednost iz `Protocol.h`; format se smatra predlogom za zamrzavanje |
| CONNECT_REPLY | `port uint16` big-endian (2 B); status nije definisan u postojećem `PortBody` | `PREDLOG — ČEKA ODOBRENJE` |
| BUSY | Prazno telo, dužina 0 | Direktno iz `Protocol.h` |
| PAIR_HELLO | `QueueNameBody`: tačno 128 B, ime reda kao bajtovi, nule dopunjavanje, završna nula obavezna | Trenutna vrednost iz `Protocol.h`; format se smatra predlogom za zamrzavanje |
| PAIR_HELLO_REPLY | `port uint16` big-endian (2 B); status nije definisan u postojećem `PortBody` | `PREDLOG — ČEKA ODOBRENJE` |
| DEVICE_DATA | Isto `DataBody`, 24 B; `messageId` se ignoriše pri prijemu, a Original dodeljuje novi ID | Direktno iz `Protocol.h` |
| GET_MESSAGES | Prazno telo, dužina 0 | Direktno iz `Protocol.h` |
| RESPONSE | `count uint16` big-endian + `isLast uint8` + niz `count` DATA tela (24 B po zapisu), ukupno 3 B hedera i najviše 12003 B pri 500 zapisa | Trenutna vrednost iz `Protocol.h`; redosled se zamrzava kao predlog |
| ERROR_MSG | `errorCode uint16` big-endian (2 B) | Direktno iz `Protocol.h` |

`PREDLOG — ČEKA ODOBRENJE` se ne smatra zamrznutim formatom dok ga A i B ne prihvate.

## 4. Handshake i tok poruke

1. `ClientLib.Connect(queueName)` poziva `OriginalMaster` na portu 5000.
2. `OriginalMaster` pronalazi ili pokreće `Original-QueueProc`.
3. Nakon što je port i proces spremni, šalje `CONNECT_REPLY` portom `Original-QueueProc`.
4. Klijent otvara direktnu TCP vezu ka `Original-QueueProc`.
5. `Original-QueueProc` šalje `PAIR_HELLO` svom paru preko `KopijaMaster` na portu 6000.
6. `KopijaMaster` pronalazi ili pokreće `Kopija-QueueProc`, čeka spremnost i šalje `PAIR_HELLO_REPLY` portom procesa.
7. Uspostavlja se direktna TCP veza `Original-QueueProc` -> `Kopija-QueueProc`.
8. Master procesi ne rutiraju `DATA`, `ACK`, `GET_MESSAGES` niti `RESPONSE`.

Jedna poruka teče ovako:

`DEVICE_DATA` -> dodela `messageId` -> `DATA` -> trajni upis -> flush -> `ACK` -> uklanjanje iz Original pending reda.

## 5. Portovi QueueProc procesa

`QueueProc` proces sluša na portu `0`, pa operativni sistem dodeljuje slobodan port. `Master` pokreće proces i prosleđuje mu handle anonimnog pipe-a kroz komandnu liniju. Kada je listener spreman, `QueueProc` upisuje dodeljeni port u pipe kao 2 bajta, big-endian. Port se ne prenosi kao argument komandne linije.

`Master` čeka prijavu spremnosti najduže `QUEUE_PROC_READY_TIMEOUT_MS` (trenutno 5000 ms). Tek po prijemu porta sme da ga vrati klijentu ili partnerskom procesu. Ako prijava ne stigne u roku, pokretanje procesa nije uspelo.

**PREDLOG — ČEKA ODOBRENJE.**

## 6. Konstante

| Konstanta | Vrednost |
|---|---:|
| `ORIGINAL_MASTER_PORT` | 5000 |
| `KOPIJA_MASTER_PORT` | 6000 |
| `PROTOCOL_VERSION` | 1 |
| `MAX_FRAME_SIZE` | 1048576 B |
| `SEND_WINDOW_SIZE` | 64 |
| `WRITE_BATCH_MAX` | 64 |
| `INTEGRITY_PACKET_MAX_RECORDS` | 500 |
| `DATA_BODY_SIZE` | 24 B |
| `ACK_BODY_SIZE` | 8 B |
| `FRAME_HEADER_SIZE` | 6 B |
| `QUEUE_NAME_MAX` | 128 B |
| `RESPONSE_HEADER_SIZE` | 3 B |
| `ERROR_BODY_SIZE` | 2 B |

## 7. Integrity update

Pri pokretanju `Original-QueueProc` inicira `GET_MESSAGES`.

1. Kopija vraća sačuvane `DATA` poruke u paketima do 500 zapisa.
2. Svaki `RESPONSE` sadrži `count` i oznaku `isLast`.
3. Paket mora imati `isLast = 1` samo za poslednji paket.
4. Prazna Kopija odgovara jednim paketom sa `count = 0`, `isLast = 1`.
5. Original obrađuje pakete tačno redom pristizanja i ne dodeljuje novi port uređajima dok nije primio i obradio poslednji paket.
6. Način prijave da red još nije spreman tokom integrity update-a je otvoreno pitanje iz odeljka 12. Uređaj koji dobije `BUSY` ponavlja `CONNECT` posle `BUSY_RETRY_DELAY_MS`.
7. Predlog toka otvara port reda za uređaje tek posle poslednjeg paketa i ažuriranja `messageId`. To nije usaglašeno sa slanjem `BUSY` preko `Original-QueueProc` pre otvaranja porta; odluka je ostavljena A i B.

## 8. Format zapisa u dnevniku

Zajednički format za Original `LocalLog` i Kopija `AppendOnlyLog`:

| Polje | Veličina | Opis |
|---|---:|---|
| Tip | 1 B | `LOG_RECORD_DATA` ili `LOG_RECORD_ACKED` |
| Payload | N B | Serijalizovano telo koje određuje tip zapisa |
| CRC32 | 4 B | CRC-32 (IEEE 802.3), big-endian, nad bajtom tipa i celim payload-om |

`LOG_RECORD_DATA` ima payload `DataBody` od 24 B, pa ceo zapis zauzima 29 B. Ovaj tip zapisa upisuju Original i Kopija. `LOG_RECORD_ACKED` ima payload `AckBody` od 8 B, pa ceo zapis zauzima 13 B; upisuje ga samo Original, nakon što primi ACK za poruku. CRC ne obuhvata sopstvena 4 bajta.

Posle restarta:

- dnevnik se čita sekvencijalno od početka;
- indeks se obnavlja isključivo iz zapisa u dnevniku;
- pri prvom nepotpunom zapisu ili zapisu sa neispravnim CRC-om, taj zapis i sav naredni sadržaj čine nevažeći rep i odbacuju se (dnevnik se odseca na početku tog zapisa);
- poruka je „pending” ako postoji njen `DATA` zapis, a ne postoji odgovarajući `ACKED` zapis;
- dnevnik je izvor istine, a indeks samo derivirani accelerator.

## 9. Dodela `messageId`

`messageId` je 64-bitni rastući broj za svaki red.

Pri pokretanju Original računa:

`nextId = max(maxIdKopije, maxIdLocalLog) + 1`

Ako oba izvora nemaju zapise, prvi `messageId` je 1. Početni broj se ne smanjuje ni pri restartu. Lokalni nepotvrđeni zapisi moraju učestvovati u izračunavanju lokalnog maksimuma.

## 10. Značenje ACK-a

`ACK` se šalje tek posle:

- uspešnog trajnog upisa poruke u dnevnik;
- poziva `FlushFileBuffers`;
- uspešnog povratka flush operacije.

Duplikat se ne upisuje ponovo. Ako se dokaže da je raniji zapis trajno sačuvan i nepovređen, duplikat dobija ACK. Ako raniji zapis nije pouzdano trajno sačuvan, ACK se ne šalje.

Dizajn v3 na jednom mestu kaže kraće „duplikat takođe vraća ACK". Ugovor zamrzava precizniju formulaciju iz plana: ACK duplikata je dozvoljen samo kada je raniji zapis već trajno sačuvan.

## 11. Vlasništvo memorije i prenosa podataka

`ClientLib.GetMessages`:

- `outMessages` i `outCount` moraju biti validni izlazni pokazivači;
- uspeli poziv alocira `outMessages` preko `malloc`-stila alokacije;
- prazan rezultat vraća `outMessages = NULL` i `outCount = 0`;
- greška vraća isti prazni izlaz;
- pozivalac mora osloboditi `outMessages` pozivom `FreeMessages(outMessages)`.

`void*` u Queue i HashMap strukturama služi samo kao opšti pokazivač na vrednost. Vlasništvo se mora eksplicitno definisati na API granici; komponente ne smeju implicitno prebaciti memoriju bez dokumentovanog realloc/free protokola.

Prenos `queueName` između komponenti mora kopirati ime u vlastiti bafer. `QueueNameBody` i predloženi wire format ne smeju zameniti vlasnički ugovor i ownership komponenti.

## 12. Otvorena pitanja

1. Konkretan format `CONNECT`, `PAIR_HELLO`, `CONNECT_REPLY` i `PAIR_HELLO_REPLY` je predlog i čeka odobrenje.
2. `RESPONSE` je u `Protocol.h` definisan kao `count uint16` pa `isLast uint8`; u ovom ugovoru je taj redosled usvojen kao predlog i čeka odobrenje.
3. Mehanizam porta koristi anonimni pipe: handle se prosleđuje procesu kroz komandnu liniju, a `QueueProc` upisuje stvarni port kao 2 bajta, big-endian. `Master` čeka do `QUEUE_PROC_READY_TIMEOUT_MS`. **PREDLOG — ČEKA ODOBRENJE.**
4. Format dnevnika iz odeljka 8 usklađen je sa `LogFormat.h`; B treba da potvrdi da je prihvaćen u ugovoru.
5. Odakle treba slati `BUSY` dok traje integrity update? Trenutni predlog otvara port za uređaje tek po završetku update-a, pa `Original-QueueProc` pre toga ne može da odgovori uređaju. Odluka je otvorena za A i B:
   - **(a)** `Original-QueueProc` sluša od starta, ali do završetka update-a na svaki zahtev uređaja odgovara samo sa `BUSY`. Prednost: `OriginalMaster` ne mora da posreduje u `BUSY` odgovorima. Mana: port procesa postaje dostupan pre nego što je red sinhronizovan.
   - **(b)** `OriginalMaster` ne vraća `CONNECT_REPLY` dok proces ne prijavi da je sinhronizovan; dok čeka, `BUSY` šalje `OriginalMaster`. Prednost: uređaji ne dobijaju port pre spremnosti reda. Mana: Master mora da prati sinhronizaciju i odgovara na ponovljene zahteve dok čeka.
6. CRC-32 (IEEE 802.3) iz formata dnevnika implementira se u `Common` u Koraku 1. Potvrditi da planirana implementacija odgovara ovom formatu.
7. `PortBody` za `CONNECT_REPLY` sadrži samo port i nema statusno polje. Predlog je da se greške prijave porukom `ERROR_MSG`; potvrditi da je to željeno ponašanje.

## Tabela odobrenja

| Odluka | A | B | Datum |
|---|---|---|---|
| Ugovor okvira i tipova poruka | ☐ | ☐ | |
| Format tela kontrolnih poruka | ☐ | ☐ | |
| Oznaka i redosled integrity paketa | ☐ | ☐ | |
| Format dnevnika i pravilo odsijecanja repa | ☐ | ☐ | |
| Datum zamrzavanja | ☐ | ☐ | |
