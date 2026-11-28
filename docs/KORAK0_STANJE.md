# Korak 0 - stanje repozitorijuma

Datum analize: 2026-11-29

## 1. Struktura repozitorijuma

Solution `Replication.sln` sadrži 14 projekata:

| Grupa | Projekti |
|---|---|
| Biblioteke (A) | `Common`, `Net`, `ClientLib` |
| Biblioteke (B) | `DataStructures`, `Storage` |
| Aplikacije (A) | `OriginalMaster`, `OriginalQueueProc`, `DeviceSimulator` |
| Aplikacije (B) | `KopijaMaster`, `KopijaQueueProc` |
| Testovi (A) | `Protocol.Tests`, `StressTests` |
| Testovi (B) | `DataStructures.Tests`, `Storage.Tests` |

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
| `ClientLib` | linkovanje `Net.lib` i `Common.lib` | LNK4006: duplo definisane ByteOrder i Protocol simboli; druga definicija se ignoriše | A |

Zbirno `26 Warning(s)`: 12 C4100 upozorenja i 14 LNK4006 upozorenja. Upozorenja je potrebno ukloniti implementacijom stubova ili razdvajanjem zavisnosti; trenutno build prolazi.

## 4. Potvrđene poznate greške

### 4.1 Potpisi `ClientLib`

**Potvrđeno.**

`ClientLib.h` deklariše `Connect(const char*)`, `SendMessage(const void*, int)` i `GetMessages(void**, int*)`, dok `ClientLib.cpp` ima:

- `Connect(char*)` umesto `Connect(const char*)`;
- `SendMessage(void*, int)` umesto `SendMessage(const void*, int)`;
- `GetMessages(/* TODO */)` bez implementacije i bez ispravnih output parametara.

Do faze 3 se ne menja kod. Predloženi povratni tipovi ostaju `bool` u trenutnoj `.h` verziji, ali u fazi 3 se analizira prelazak na `int` kod greške ako postoji potreba za razlikovanjem rezultata.

### 4.2 `PendingQueue`

**Potvrđeno.**

`PendingQueue.h` čuva samo `uint64_t messageId` kroz `Add/Remove`. Nema polja za `DataBody` i ne čuva `deviceNumber`, `current`, `voltage` niti `power`. Implementacija u `PendingQueue.cpp` je TODO placeholder.

## 5. TODO i placeholder testovi

- Ukupan broj `.cpp` fajlova u repozitorijumu: **49**.
- `.cpp` fajlova koji sadrže barem jedan `TODO`: **49**.
- Mogu se smatrati širokim placeholder/skeleton skupom jer svi `.cpp` fajlovi sadrže TODO marker ili TODO placeholder komentare.
- Testova sa `ASSERT_TRUE(true)`: **11**.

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
