# IW1RMM CW Encoder — Case CYD2USB (5,5 mm)
21 dicembre 2026 — Variante estetica approvata; montaggio reale ancora da collaudare.

## Contenuto
- **stl/**: quattro STL da stampare separatamente: nuovo frontale, nuovo retro, Speaker-Cap e Washer originali.
- **Assieme-CYD2USB.scad**: quattro parti alle coordinate originali; attivare `vista_esplosa` per separarle visivamente; `trasparente` per visualizzare il frontale trasparente nella preview F5.
- **Assieme-CYD2USB.3mf**: modello di visualizzazione dell'assieme, in quattro componenti distinti. Non usarlo per stampare il case già assemblato: importare i singoli STL.
- **Case-CYD2USB.scad**: sorgente parametrico dei due gusci, a partire dagli STL conservati in `originali/`.
- **anteprime/**: assieme, interno senza frontale e vista esplosa, ottenuti dai quattro STL effettivi. I colori sono solo illustrativi.
- **ESPORTA_STL.bat**: rigenera i due gusci da OpenSCAD; gli accessori originali non vengono modificati.

## Quote e modifiche
Ingombro nominale assieme 90 × 56 × 23 mm; coordinate Z da -16 a +7 mm.
Apertura USB comune nominale di sottrazione 21,7 × 6,3 mm (prima dell'unione con quella originale), da Y=11,15 a 32,85 e Z=-4 a 2,3 mm. Quote stimate da Codex su fotografie.
Incisione verticale «CW Encoder», font Liberation Sans Bold, 5,5 mm, profondità 0,4 mm. Estensione effettiva circa 43,99 mm; posizione mediana sulla fascia frontale. Rispetto alla versione a 6,5 mm non cambia l'apertura USB.
I due accessori sono stati recuperati senza modifiche dal repository pubblico:
- https://github.com/mfalco1959/IW1RMM_CW_Encoder/blob/main/IW1RMM_CW_Encoder/hardware/Speaker-Cap.stl
- https://github.com/mfalco1959/IW1RMM_CW_Encoder/blob/main/IW1RMM_CW_Encoder/hardware/Washer.stl

## Controllo digitale
Quattro mesh chiuse, ciascuna con un componente connesso, zero bordi non a due facce, zero facce di area nulla (confronto vertici a 0,00001 mm).
| Pezzo | Triangoli |
|---|---:|
| Frontale | 14.768 |
| Retro | 21.196 |
| Speaker-Cap | 2.102 |
| Washer | 904 |

Tutti i pezzi sono posizionati nelle coordinate originali, senza rotazioni o spostamenti di montaggio. Nella vista esplosa i due accessori e il frontale sono spostati solo lungo Z.
Il controllo booleano CGAL non rileva volume comune fra retro e Speaker-Cap, né fra retro e Washer. Frontale-retro: intersezione dell'ordine di 1,13 mm³ sia nel modello originale sia in quello modificato. La mesh dell'intersezione CGAL non è manifold (superfici coincidenti e contatti); pertanto il valore è indicativo, non una misura di tolleranza. Le quattro mesh da stampare sono invece chiuse. La modifica non introduce una nuova interferenza significativa tra i gusci.
La scheda, l'altoparlante e i connettori fisici non sono inclusi nell'assieme CAD. Non è stato svolto un collaudo di stampa o montaggio reale. Verificare in particolare l'accessibilità dei due connettori USB e la tolleranza d'accoppiamento dei gusci prima di dichiarare la release collaudata.
