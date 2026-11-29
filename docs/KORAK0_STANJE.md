# Korak 0 - stanje repozitorijuma

Datum analize: 2026-11-29

## 1. Struktura repozitorijuma

Solution `Replication.sln` sadrži 14 projekata:

| Grupa | Projekti |
|---|---|
| Biblioteke (A) | `Common`, `Net`, `ClientLib` |
| Biblioteke (B) | `DataStructures`, `Storage` |
| Aplikacije (A) | `OriginalMaster`, `OriginalQueueProc`, `StressTests` |
| Aplikacije (B) | `KopijaMaster`, `KopijaQueueProc` |
| Testovi (A) | `Protocol.Tests` |
| Testovi (B) | `DataStructures.Tests`, `Storage.Tests` |
| Simulator (B) | `DeviceSimulator` |

`DeviceSimulator` je u tabeli vlasništva naveden kao B. U solution je vlasniku radi pregledne klasifikacije izvedena kao B.

### ProjectReference zavisnosti

| Projekat | Zavisnosti |
|---|---|
| `Net` | `Common` |
| `Storage` | `Common`, `DataStructures` |
| `ClientLib` | `Common`, `Net` |
| `OriginalMaster` | `Common`, `DataStructures`, `Net` |
| `KopijaMaster` | `Common`, `DataStructures`, `Net` |
| `OriginalQueueProc` | `Common`, `DataStructures`, `Net`, `Storage` |
| `KopijaQueueProc` | `Common`, `DataStructures`, `Net`, `Storage` |
| `DeviceSimulator` | `Common`, `ClientLib` |
| `Protocol.Tests` | `Common` |
| `DataStructures.Tests` | `DataStructures` |
| `Storage.Tests` | `Storage`, `DataStructures`, `Common` |
| `StressTests` | `ClientLib`, `Common`, `Net` |
| `Common` i `DataStructures` | nema `ProjectReference` zavisnosti |

## 2. x64 Debug build

Izvršena komanda:

```powershell
& "C:\Program Files\Microsoft Visual Studio\18\MSBuild\Current\Bin\MSBuild.exe" Replication.sln /m /t:Build /p:Configuration=Debug /p:Platform=x64
```

Rezultat: **Build succeeded**, 0 grešaka, 26 upozorenja.

## 3. Greške i upozorenja

| Projekat | Fajl | Opis | Vlasnik |
|---|---|---|---|
| `Common` | `src\lib\Common\Protocol.cpp` | C4100: 12 neiskorišćenih parametara u stub/prototip funkcija | A |
| `ClientLib` | linkovanje `Net.lib` i `Common.lib` | LNK4006: ranije su se duplo definisali ByteOrder i Protocol simboli; prenos `Common.lib` kroz `Net` je sada isključen, pa se LNK4006 više ne javlja | A |

Završno: `Build succeeded`, 0 grešaka, 12 C4100 upozorenja. U `Protocol.cpp` ostaje 12 stub funkcijskih parametara; C4100 se rešava u Koraku 1 implementacijom Protocol-a.

## 4. Potvrđene poznate greške

### 4.1 Potpisi `ClientLib`

**Potvrđeno.**

`ClientLib.h` deklariše `Connect(const char*)`, `SendMessage(const void*, int)` i `GetMessages(void**, int*)`, dok `ClientLib.cpp` ima:

- `Connect(char*)` umesto `Connect(const char*)`;
- `SendMessage(void*, int)` umesto `SendMessage(const void*, int)`;
- `GetMessages(/* TODO */)` bez implementacije i bez ispravnih output parametara.

Finalni javni potpis ostaje `bool` za `Connect`, `SendMessage` i `GetMessages`, a `GetMessages` alocira niz i vraća ga putem `void** outMessages`, broj stavki putem `int* outCount`. Pozivalac oslobađa rezultat pozivom `FreeMessages(void* messages)`. Povratni tip `bool` je konačan za Korak 0 i fazu 3; prelazak na detaljnije kodove grešaka nije deo ove faze i ne menja potpis bez javne odluke.

### 4.2 `PendingQueue`

**Potvrđeno.**

`PendingQueue.h` čuva samo `uint64_t messageId` kroz `Add/Remove`. Nema polja za `DataBody` i ne čuva `deviceNumber`, `current`, `voltage` niti `power`. Implementacija u `PendingQueue.cpp` je TODO placeholder.

Poznata ograničenja privremene implementacije: pending red je fiksan niz od 64 elementa, koristi linearnu pretragu, nema FIFO garanciju pri `Get(index)` i nema zaključavanje. To je privremena implementacija za Korak 0. U Koraku 3 zamenjuje se FIFO redom i mapom po `messageId`, uz zaštitu preko `Sync.h`. Kapacitet 64 mora da se prevaziđe u Koraku 4 zbog vraćanja nepotvrđenih poruka iz `LocalLog` posle restarta.

## 5. TODO i placeholder testovi

- Ukupan broj `.cpp` fajlova u repozitorijumu: **49**.
- `.cpp` fajlova koji sadrže barem jedan `TODO`: **49**.
- Mogu se smatrati širokim placeholder/skeleton skupom jer svi `.cpp` fajlovi sadrže TODO marker ili TODO placeholder komentare.
- Testova sa `ASSERT_TRUE(true)`: **11**.

### Tabela placeholder testova

| Fajl | Vlasnik | Zamenjuje u koraku |
|---|---|---|
| `tests/Protocol.Tests/ByteOrderTests.cpp` | A | Korak 1 |
| `tests/Protocol.Tests/FrameTests.cpp` | A | Korak 1 |
| `tests/DataStructures.Tests/RingBufferTests.cpp` | B | Korak 1 |
| `tests/DataStructures.Tests/DynamicArrayTests.cpp` | B | Korak 1 |
| `tests/DataStructures.Tests/QueueTests.cpp` | B | Korak 1 |
| `tests/DataStructures.Tests/LinkedListTests.cpp` | B | Korak 1 |
| `tests/DataStructures.Tests/HashMapTests.cpp` | B | Korak 1 |
| `tests/Storage.Tests/AppendOnlyLogTests.cpp` | B | Korak 1 |
| `tests/Storage.Tests/LogIndexTests.cpp` | B | Korak 1 |
| `tests/StressTests/ThroughputTest.cpp` | A | Korak 7 |
| `tests/StressTests/IntegrityUpdateTest.cpp` | A | Korak 7 |

Ova lista obuhvata svih 11 testova sa `ASSERT_TRUE(true)`. Ne menjaju se u ovoj fazi.

## 6. Otvoreni blokeri

| Bloker | Projekat/fajl | Vlasnik | Plan |
|---|---|---|---|
| Duplo definisani simboli `ByteOrder`/`Protocol` u linkovanju | `Common`, `Net`, `ClientLib` | A | Ostaje uočen bloker pre sledeće faze; poslednji build je bez upozorenja i duplikati nisu ponovili se |
| Većina implementacija je TODO skeleton | komponente svih članova | A i B | Ne ispraviti van domena |

## 7. Rezultat Faze 3

U Fazi 3 ispravke su primenjene samo u vlasničkom delu člana A:

| Stavka | Build posle izmene | Test | Commit |
|---|---|---|---|
| Potpisi i stub `ClientLib` | uspešan, 14 upozorenja, 0 grešaka | build celog solutiona | `31078e8 fix(clientlib): align public signatures and add empty stub` |
| `PendingQueue` čuva ceo `DataBody` | uspešan, 0 upozorenja, 0 grešaka | build celog solutiona | `4927e48 fix(queueproc): store full DataBody in PendingQueue` |
| `Sync.h` i stvarni testovi | uspešan, 0 upozorenja, 0 grešaka | `Protocol.Tests`: svi testovi prošli | `d700195 feat(common): add Win32 Sync wrappers and tests` |

Izvršeni stvarni testovi u `Protocol.Tests`:

- `SyncTwoThreadsIncrementCounter`: `PASS` sa tačnim rezultatom `200000`;
- `SyncEventTimeoutAndSignal`: `PASS`;
- `SyncThreadJoinWaitsForCompletion`: `PASS`.

## 8. Završni rezultat

Posle faze B izvršen je celosolution `Clean + Rebuild` za x64 Debug:

- Rezultat: **Build succeeded**;
- Greške: **0**;
- Upozorenja: **12**;
- Upozorenja su svih 12 C4100 iz stub parametara u `src/lib/Common/Protocol.cpp`;
- LNK4006 upozorenja nisu ponovila se posle isključenja automatskog prenosa `Common.lib` kroz `Net.vcxproj`.
- C4100 se rešava u Koraku 1 zajedno sa implementacijom Protocol-a, ne u Koraku 0.

Pokrenut je `Protocol.Tests`:

- `FrameHeaderSerialization`: PASS;
- `Uint32BigEndian`: PASS;
- `SyncTwoThreadsIncrementCounter`: PASS;
- `SyncEventTimeoutAndSignal`: PASS;
- `SyncThreadJoinWaitsForCompletion`: PASS.

Rebuild` za x64 Debug:

- Rezultat: **Build succeeded**;
- Greške: **0**;
- Upozorenja: **12 C4100**;
- LNK4006 upozorenja: **nisu ponovila se**;
- `Protocol.Tests`: završni executable porodi 5 `PASS` rezultata.
